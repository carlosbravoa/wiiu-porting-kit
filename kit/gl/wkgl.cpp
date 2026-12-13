// wkgl: the subset of OpenGL ES 3.0 that the kit's games use, implemented on
// the Wii U's GX2 API. Shaders are compiled at build time (wkgl_shaders.py,
// CafeGLSL) and found at link time by a hash of the GLSL source text.
// Wii U only; on desktop the games use the system's real OpenGL ES.
#include "wkgl_sdl.h"
// The build force-includes wkgl_sdl.h into every source, this one included:
// drop its redirects here so the wrappers below reach the real SDL functions.
#undef SDL_CreateWindow
#undef SDL_GL_CreateContext
#undef SDL_GL_DeleteContext
#undef SDL_GL_MakeCurrent
#undef SDL_GL_SwapWindow
#undef SDL_GL_SetSwapInterval
#undef SDL_GL_SetAttribute
#undef SDL_GL_GetAttribute
#undef SDL_GL_GetDrawableSize
#undef SDL_GetWindowSize
#undef SDL_GL_GetProcAddress
#undef SDL_RenderPresent

#include <GLES3/gl3.h>
#include <coreinit/debug.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <gx2/sampler.h>
#include <gx2/texture.h>
#include <whb/gfx.h>
#include "wiiukit.h"
#include <gx2/clear.h>
#include <gx2/context.h>
#include <gx2/display.h>
#include <gx2/draw.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/shaders.h>
#include <gx2/state.h>
#include <gx2/surface.h>
#include <gx2/swap.h>
#include <gx2/utils.h>
#include <coreinit/cache.h>
#include <malloc.h>
#include <map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define WKLOG(...) OSReport("wkgl: " __VA_ARGS__)

// SDL's Wii U video driver turns MEM1 (32 MB of fast embedded memory) into a heap while
// the app has the screen, and destroys it when the console takes the screen away.
extern "C" void *WIIU_GfxHeap_MEM1Alloc(uint32_t align, uint32_t size);
extern "C" void WIIU_GfxHeap_MEM1Free(void *block);

// GPU timestamps (in libwut, not declared in its headers).
extern "C" void GX2SampleBottomGPUCycle(uint64_t *result);
extern "C" OSTime GX2GPUTimeToCPUTime(uint64_t gpuTime);
#define WKGL_NO_TIMESTAMP 0ull                      // not written by the GPU yet
#define WKGL_BAD_TIMESTAMP 0xFFFFFFFFFFFFFFFFull    // what Cemu writes instead of a time
#define WKGL_TIME_ELAPSED 0x88BF                    // GL_TIME_ELAPSED_EXT
#define WKGL_GPU_DISJOINT 0x8FBB                    // GL_GPU_DISJOINT_EXT
static uint64_t gpuTicksToNs(uint64_t from, uint64_t to) {
    OSTime a = GX2GPUTimeToCPUTime(from), b = GX2GPUTimeToCPUTime(to);
    return b > a ? (uint64_t)OSTicksToNanoseconds((uint64_t)(b - a)) : 0;
}

namespace {

// The size drawn into: the TV's own resolution (1920x1080 when the console is set to 1080p),
// or 1280x720 when the content holds a file named wkgl-720p.
int FB_W = 1280, FB_H = 720;
// The size actually drawn into, when lower: the game still sees FB_W x FB_H (viewport and
// scissor are scaled) and the console scales the picture up to the screen. Pixel work is
// most of a 3D game's GPU time, so 720p on a 1080p TV costs well under half. Set by a
// content file wkgl-res holding a height (720, 900...), or live with `remote set res H`.
int RT_W = 1280, RT_H = 720;
const int MAX_ATTRIBS = 16;

// ---- objects ----------------------------------------------------------------

struct Buffer {
    void *data = nullptr;
    size_t size = 0;
    unsigned drawnTag = 0; // the last frame (tag) that drew from it: see inFlight()
};

struct Attrib {
    bool enabled = false;
    GLint size = 4;
    GLenum type = GL_FLOAT;
    bool normalized = false;
    GLsizei stride = 0;
    size_t offset = 0;
    GLuint buffer = 0;
    GLuint divisor = 0;
};

struct VertexArray {
    Attrib attribs[MAX_ATTRIBS];
    GLuint elementBuffer = 0;
    uint32_t serial = 0; // bumped on every change, for the fetch shader cache
};

struct Shader {
    GLenum type = 0;
    std::string source;
};

struct Uniform {
    std::string name;
    int vsOffset = -1, psOffset = -1; // in floats, -1 if absent in that stage
    int regs = 0;                      // vec4 registers the whole uniform occupies
    int elemRegs = 1;                  // registers per array element
    int elemFloats = 4;                // floats the GL setter writes per register
    bool isInt = false;
    int samplerVs = -1, samplerPs = -1; // sampler locations, -1 if not a sampler
    int unit = 0;
    std::vector<uint32_t> data; // regs * 4 words
    bool dirty = true;
};

const int MAX_UNITS = 8;

struct Texture {
    GX2Texture tex{};
    GX2Sampler sampler{};
    bool allocated = false;
    bool samplerDirty = true;
    bool cpuWritable = false; // linear layout the CPU can fill row by row
    GLenum minFilter = GL_NEAREST_MIPMAP_LINEAR, magFilter = GL_LINEAR, wrapS = GL_REPEAT, wrapT = GL_REPEAT;
    GLenum compareMode = GL_NONE, compareFunc = GL_LEQUAL;
    bool isDepth = false;
    unsigned drawnTag = 0; // the last frame (tag) that sampled it
};

struct Framebuffer {
    GLuint colorTex = 0, depthTex = 0;
    GX2ColorBuffer color{};
    GX2DepthBuffer depth{};
    bool dirty = true;
};

// A fetch shader depends only on the attribute layout (locations, formats, divisors), not
// on the buffers: one is built per distinct layout and shared by every VAO that has it.
// Building one per draw (a game drawing many meshes with one program) costs an allocation
// and a GPU shader-cache flush each time.
struct FetchShader {
    GX2FetchShader shader{};
    void *program = nullptr;
    int count = 0;
    int slotAttrib[MAX_ATTRIBS];
};

struct FetchBinding { // a program's last VAO and the fetch shader it resolved to
    uint32_t vaoSerial = 0;
    GLuint vao = 0;
    FetchShader *fs = nullptr;
};

struct Query { // GL_TIME_ELAPSED_EXT: two GPU timestamps, in their own cache line
    uint64_t *ts = nullptr;
};

struct Program {
    GLuint vs = 0, fs = 0;
    GX2VertexShader *gvs = nullptr;
    GX2PixelShader *gps = nullptr;
    GX2ShaderMode mode = GX2_SHADER_MODE_UNIFORM_REGISTER;
    std::vector<Uniform> uniforms;
    std::string log;
    bool linked = false;
    int clipUniform = -1; // wkgl_clip, added to every vertex shader at build time
    int verboseDraws = 0;
    FetchBinding fetch;
};

template <class T> struct Table {
    std::vector<T *> items{nullptr};
    GLuint add() {
        for (size_t i = 1; i < items.size(); i++)
            if (!items[i]) { items[i] = new T(); return (GLuint)i; }
        items.push_back(new T());
        return (GLuint)items.size() - 1;
    }
    T *get(GLuint id) { return id < items.size() ? items[id] : nullptr; }
    void remove(GLuint id) {
        if (id && id < items.size()) { delete items[id]; items[id] = nullptr; }
    }
};

// ---- context ----------------------------------------------------------------

struct State {
    bool ready = false;
    GX2ContextState *ctx = nullptr;
    GX2ColorBuffer color{};
    GX2DepthBuffer depth{};
    GX2ColorBuffer resolve{}; // the multisampled colour buffer, resolved for the screen
    int aa = 1;               // samples per pixel: 1, 2 or 4
    bool colorMem1 = false, depthMem1 = false, auxMem1 = false, resolveMem1 = false;
    bool scanEnabled = false;
    int swapInterval = 1;

    Table<Buffer> buffers;
    Table<VertexArray> vaos;
    Table<Shader> shaders;
    Table<Program> programs;
    Table<Texture> textures;
    Table<Framebuffer> framebuffers;
    GLuint fbo = 0;
    int activeUnit = 0;
    GLuint unitTex[MAX_UNITS] = {};
    int unpackAlign = 4;
    bool scissorTest = false;
    int scissor[4] = {0, 0, FB_W, FB_H};
    unsigned colorMask = 15; // GX2_CHANNEL_MASK_* bits: R=1 G=2 B=4 A=8
    GX2ColorBuffer dummyColor{}; // bound behind depth-only framebuffers
    float clearDepth = 1.0f;
    // HOME menu / closing: the console takes the screen away. From then on no GX2 call may be
    // made until it is given back, or the release never completes and the console hangs.
    bool background = false;
    unsigned frame = 0;
    // The GPU draws frame N while the CPU builds frame N+1. A frame's tag is frame + 1;
    // every frame up to `completed` has finished on the GPU, so storage it used is free.
    unsigned completed = 0;
    OSTime prevSubmit = 0; // GX2 timestamp at the end of the previous frame's commands
    int lastRes = 0, lastAa = 0; // the last `remote set res` / `aa` seen

    std::map<std::vector<uint32_t>, FetchShader *> fetchCache;
    FetchShader *lastFetch = nullptr;
    Table<Query> queries;
    GLuint activeQuery = 0;
    bool disjoint = false;

    // Measuring, switched from the PC with `remote set NAME VALUE` (see swap):
    // stats = log draws, vertices and GPU time every 5 s; tiny = clip every draw to 8x8
    // pixels (what is left is vertex and CPU cost); nofbo = skip draws into framebuffer
    // objects (shadow maps); nodraw = skip every draw.
    // fullsync = the old swap (CPU and GPU take turns), for comparison.
    struct { int stats, tiny, nofbo, nodraw, fullsync; } dbg = {};
    struct { unsigned draws, fetchBuilds, fetchSwitches, frames; uint64_t verts, gpuNs, cpuNs; } st = {};
    uint64_t *frameTs = nullptr; // GPU timestamps at the start and end of a frame: one cache line per frame, two frames
    OSTime statT0 = 0, frameT0 = 0;

    GLuint arrayBuffer = 0, vao = 0, program = 0;
    GLuint lastProgram = 0;
    GLenum error = GL_NO_ERROR;

    float clearColor[4] = {0, 0, 0, 0};
    int vp[4] = {0, 0, FB_W, FB_H};
    bool depthTest = false, depthMask = true, blend = false, cull = false, polyOffset = false;
    GLenum depthFunc = GL_LESS, blendSrc = GL_ONE, blendDst = GL_ZERO, cullFace = GL_BACK, frontFace = GL_CCW;
    GLenum blendSrcA = GL_ONE, blendDstA = GL_ZERO, blendEq = GL_FUNC_ADD, blendEqA = GL_FUNC_ADD;
    bool blendConstDirty = false;
    float blendConst[4] = {0, 0, 0, 0};
    float polyFactor = 0, polyUnits = 0;
    bool dirtyRaster = true, dirtyViewport = true;

    std::vector<void *> retired[3]; // buffer storage freed two frames after its last use
} S;

// Extra logging (shader reflection) when the content holds a file named wkgl-verbose.
bool wkglVerbose() {
    static int v = -1;
    if (v < 0) { FILE *f = fopen(wk_data_path("wkgl-verbose"), "rb"); v = f ? 1 : 0; if (f) fclose(f); }
    return v == 1;
}

void setError(GLenum e) { if (S.error == GL_NO_ERROR) S.error = e; }

VertexArray *curVao() {
    static VertexArray defaultVao;
    VertexArray *v = S.vaos.get(S.vao);
    return v ? v : &defaultVao;
}

void *gpuAlloc(size_t size, size_t align) {
    void *p = memalign(align, (size + align - 1) & ~(align - 1));
    if (!p) WKLOG("out of memory allocating %u bytes\n", (unsigned)size);
    return p;
}

void retire(void *p) { if (p) S.retired[0].push_back(p); }

// In the background (HOME menu, closing) no GX2 call may run: the console has taken the GPU
// and a call can block forever. Cache flushes from uploads then only write the CPU's cache
// back; the console's own GPU work in between leaves the GPU's caches cold anyway.
void invalidate(GX2InvalidateMode mode, void *p, uint32_t size) {
    if (!p || !size) return;
    if (S.background) DCFlushRange(p, size);
    else GX2Invalidate(mode, p, size);
}

unsigned curTag() { return S.frame + 1; }
uint64_t *frameStamps(unsigned tag) { return S.frameTs + (tag & 1) * 8; }
bool inFlight(unsigned tag) { return tag > S.completed; } // the GPU may still read it

// Wait until the GPU has run everything queued so far (rare: CPU writes into a texture
// a queued draw still samples).
void gpuIdle() {
    if (!S.ready || S.background) return;
    GX2DrawDone();
    S.completed = curTag();
}

// Render targets live in MEM1 when they fit: every pixel drawn is read and written
// there (colour, depth, blending), several times faster than main memory (MEM2).
void *targetAlloc(uint32_t size, uint32_t align, bool *inMem1) {
    void *p = WIIU_GfxHeap_MEM1Alloc(align, size);
    *inMem1 = p != nullptr;
    return p ? p : gpuAlloc(size, align);
}
void targetFree(void *p, bool inMem1) {
    if (!p) return;
    if (inMem1) WIIU_GfxHeap_MEM1Free(p);
    else free(p);
}
void freeSurfaceBuffers() {
    targetFree(S.color.surface.image, S.colorMem1);
    targetFree(S.color.aaBuffer, S.auxMem1);
    targetFree(S.depth.surface.image, S.depthMem1);
    targetFree(S.resolve.surface.image, S.resolveMem1);
    memset(&S.color, 0, sizeof S.color);
    memset(&S.depth, 0, sizeof S.depth);
    memset(&S.resolve, 0, sizeof S.resolve);
}

void initColorSurface(GX2ColorBuffer &cb, GX2AAMode aa, GX2SurfaceUse use) {
    GX2Surface &cs = cb.surface;
    cs.dim = GX2_SURFACE_DIM_TEXTURE_2D;
    cs.width = RT_W; cs.height = RT_H; cs.depth = 1; cs.mipLevels = 1;
    cs.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
    cs.aa = aa;
    cs.use = use;
    cs.tileMode = GX2_TILE_MODE_DEFAULT;
    cb.viewNumSlices = 1;
    GX2CalcSurfaceSizeAndAlignment(&cs);
    GX2InitColorBufferRegs(&cb);
}

// The screen's render targets: colour and depth at RT_W x RT_H with S.aa samples per
// pixel. Multisampled, they are resolved every frame into S.resolve, which is shown.
// MEM1 goes first to what is touched most: colour, depth, then the resolved copy.
void initSurfaceBuffers() {
    GX2AAMode aa = S.aa >= 4 ? GX2_AA_MODE4X : S.aa >= 2 ? GX2_AA_MODE2X : GX2_AA_MODE1X;
    initColorSurface(S.color, aa, aa == GX2_AA_MODE1X ? GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV : GX2_SURFACE_USE_COLOR_BUFFER);
    S.color.surface.image = targetAlloc(S.color.surface.imageSize, S.color.surface.alignment, &S.colorMem1);
    if (aa != GX2_AA_MODE1X) {
        uint32_t size = 0, align = 0;
        GX2CalcColorBufferAuxInfo(&S.color, &size, &align);
        S.color.aaBuffer = targetAlloc(size, align, &S.auxMem1);
        S.color.aaSize = size;
        if (S.color.aaBuffer) { // the sample-mask buffer starts "all samples equal"
            memset(S.color.aaBuffer, 0xCC, size);
            GX2Invalidate(GX2_INVALIDATE_MODE_CPU, S.color.aaBuffer, size);
        }
    }

    GX2Surface &ds = S.depth.surface;
    ds.dim = GX2_SURFACE_DIM_TEXTURE_2D;
    ds.width = RT_W; ds.height = RT_H; ds.depth = 1; ds.mipLevels = 1;
    ds.format = GX2_SURFACE_FORMAT_FLOAT_R32;
    ds.aa = aa;
    ds.use = aa == GX2_AA_MODE1X ? (GX2SurfaceUse)(GX2_SURFACE_USE_DEPTH_BUFFER | GX2_SURFACE_USE_TEXTURE) : GX2_SURFACE_USE_DEPTH_BUFFER;
    ds.tileMode = GX2_TILE_MODE_DEFAULT;
    S.depth.viewNumSlices = 1;
    S.depth.depthClear = 1.0f;
    GX2CalcSurfaceSizeAndAlignment(&ds);
    GX2InitDepthBufferRegs(&S.depth);
    ds.image = targetAlloc(ds.imageSize, ds.alignment, &S.depthMem1);

    if (aa != GX2_AA_MODE1X) {
        initColorSurface(S.resolve, GX2_AA_MODE1X, GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV);
        S.resolve.surface.image = targetAlloc(S.resolve.surface.imageSize, S.resolve.surface.alignment, &S.resolveMem1);
    }
    wk_log("wkgl: %dx%d, %dx AA; colour %s, depth %s%s", RT_W, RT_H, 1 << (int)aa, S.colorMem1 ? "MEM1" : "MEM2",
           S.depthMem1 ? "MEM1" : "MEM2", aa == GX2_AA_MODE1X ? "" : S.resolveMem1 ? ", resolved MEM1" : ", resolved MEM2");
}

// What the screen shows: the colour buffer, or its resolved copy when multisampled.
GX2ColorBuffer *shownBuffer() { return S.color.aaBuffer ? &S.resolve : &S.color; }

void initSurface(GX2Surface &s, int w, int h, GX2SurfaceFormat fmt, uint32_t use, GX2TileMode tile) {
    memset(&s, 0, sizeof s);
    s.dim = GX2_SURFACE_DIM_TEXTURE_2D;
    s.width = (uint32_t)w; s.height = (uint32_t)h; s.depth = 1; s.mipLevels = 1;
    s.format = fmt; s.aa = GX2_AA_MODE1X; s.use = (GX2SurfaceUse)use; s.tileMode = tile;
    GX2CalcSurfaceSizeAndAlignment(&s);
}

// Size of the surface currently drawn into.
void targetSize(int *w, int *h) {
    *w = RT_W; *h = RT_H;
    Framebuffer *f = S.framebuffers.get(S.fbo);
    if (!f) return;
    Texture *t = S.textures.get(f->colorTex ? f->colorTex : f->depthTex);
    if (t && t->allocated) { *w = (int)t->tex.surface.width; *h = (int)t->tex.surface.height; }
}

void refreshFramebuffer(Framebuffer &f) {
    if (!f.dirty) return;
    f.dirty = false;
    Texture *c = S.textures.get(f.colorTex), *d = S.textures.get(f.depthTex);
    if (c && c->allocated) {
        memset(&f.color, 0, sizeof f.color);
        f.color.surface = c->tex.surface;
        f.color.viewNumSlices = 1;
        GX2InitColorBufferRegs(&f.color);
    }
    if (d && d->allocated) {
        memset(&f.depth, 0, sizeof f.depth);
        f.depth.surface = d->tex.surface;
        f.depth.viewNumSlices = 1;
        f.depth.depthClear = 1.0f;
        GX2InitDepthBufferRegs(&f.depth);
    }
}

// GX2 always has a colour buffer bound. Behind a depth-only framebuffer goes a
// throwaway one of the same size, with colour writes masked off.
GX2ColorBuffer *dummyColorFor(int w, int h) {
    GX2Surface &s = S.dummyColor.surface;
    if ((int)s.width != w || (int)s.height != h || !s.image) {
        retire(s.image);
        memset(&S.dummyColor, 0, sizeof S.dummyColor);
        initSurface(s, w, h, GX2_SURFACE_FORMAT_UNORM_R8, GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_COLOR_BUFFER,
                    GX2_TILE_MODE_DEFAULT);
        S.dummyColor.viewNumSlices = 1;
        GX2InitColorBufferRegs(&S.dummyColor);
        s.image = gpuAlloc(s.imageSize, s.alignment);
    }
    return &S.dummyColor;
}

GX2ColorBuffer *curColor() {
    Framebuffer *f = S.framebuffers.get(S.fbo);
    if (!f) return &S.color;
    refreshFramebuffer(*f);
    Texture *c = S.textures.get(f->colorTex);
    return c && c->allocated ? &f->color : nullptr;
}
GX2DepthBuffer *curDepth() {
    Framebuffer *f = S.framebuffers.get(S.fbo);
    if (!f) return &S.depth;
    refreshFramebuffer(*f);
    Texture *d = S.textures.get(f->depthTex);
    return d && d->allocated ? &f->depth : nullptr;
}

void bindTargets() {
    if (S.background) return; // redone when the console gives the GPU back
    GX2SetContextState(S.ctx);
    GX2ColorBuffer *c = curColor();
    GX2DepthBuffer *d = curDepth();
    if (!c) {
        int w, h;
        targetSize(&w, &h);
        c = dummyColorFor(w, h);
    }
    GX2SetColorBuffer(c, GX2_RENDER_TARGET_0);
    if (d) GX2SetDepthBuffer(d);
    GX2SetRasterizerClipControlEx(TRUE, TRUE, FALSE); // OpenGL clip space: z in [-w, w]
    S.dirtyRaster = S.dirtyViewport = true;
    S.lastProgram = 0;
    S.lastFetch = nullptr;
}

// ---- GL -> GX2 mappings -----------------------------------------------------

GX2CompareFunction compareFunc(GLenum f) {
    switch (f) {
    case GL_NEVER: return GX2_COMPARE_FUNC_NEVER;
    case GL_LESS: return GX2_COMPARE_FUNC_LESS;
    case GL_EQUAL: return GX2_COMPARE_FUNC_EQUAL;
    case GL_LEQUAL: return GX2_COMPARE_FUNC_LEQUAL;
    case GL_GREATER: return GX2_COMPARE_FUNC_GREATER;
    case GL_NOTEQUAL: return GX2_COMPARE_FUNC_NOT_EQUAL;
    case GL_GEQUAL: return GX2_COMPARE_FUNC_GEQUAL;
    default: return GX2_COMPARE_FUNC_ALWAYS;
    }
}

GX2BlendMode blendMode(GLenum f) {
    switch (f) {
    case GL_ZERO: return GX2_BLEND_MODE_ZERO;
    case GL_ONE: return GX2_BLEND_MODE_ONE;
    case GL_SRC_COLOR: return GX2_BLEND_MODE_SRC_COLOR;
    case GL_ONE_MINUS_SRC_COLOR: return GX2_BLEND_MODE_INV_SRC_COLOR;
    case GL_SRC_ALPHA: return GX2_BLEND_MODE_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return GX2_BLEND_MODE_INV_SRC_ALPHA;
    case GL_DST_ALPHA: return GX2_BLEND_MODE_DST_ALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return GX2_BLEND_MODE_INV_DST_ALPHA;
    case GL_DST_COLOR: return GX2_BLEND_MODE_DST_COLOR;
    case GL_ONE_MINUS_DST_COLOR: return GX2_BLEND_MODE_INV_DST_COLOR;
    case GL_SRC_ALPHA_SATURATE: return GX2_BLEND_MODE_SRC_ALPHA_SAT;
    case GL_CONSTANT_COLOR: return GX2_BLEND_MODE_BLEND_FACTOR;
    case GL_ONE_MINUS_CONSTANT_COLOR: return GX2_BLEND_MODE_INV_BLEND_FACTOR;
    case GL_CONSTANT_ALPHA: return GX2_BLEND_MODE_CONSTANT_ALPHA;
    case GL_ONE_MINUS_CONSTANT_ALPHA: return GX2_BLEND_MODE_INV_CONSTANT_ALPHA;
    default: return GX2_BLEND_MODE_ONE;
    }
}

GX2BlendCombineMode blendCombine(GLenum eq) {
    switch (eq) {
    case GL_FUNC_SUBTRACT: return GX2_BLEND_COMBINE_MODE_SUB;
    case GL_FUNC_REVERSE_SUBTRACT: return GX2_BLEND_COMBINE_MODE_REV_SUB;
    case GL_MIN: return GX2_BLEND_COMBINE_MODE_MIN;
    case GL_MAX: return GX2_BLEND_COMBINE_MODE_MAX;
    default: return GX2_BLEND_COMBINE_MODE_ADD;
    }
}

bool attribFormat(const Attrib &a, GX2AttribFormat *fmt, uint32_t *mask) {
    static const uint32_t masks[5] = {
        0,
        GX2_SEL_MASK(0, 4, 4, 5), // x 0 0 1
        GX2_SEL_MASK(0, 1, 4, 5), // x y 0 1
        GX2_SEL_MASK(0, 1, 2, 5), // x y z 1
        GX2_SEL_MASK(0, 1, 2, 3),
    };
    if (a.size < 1 || a.size > 4) return false;
    *mask = masks[a.size];
    uint32_t f = 0;
    if (a.type == GL_FLOAT) {
        static const uint32_t t[5] = {0, GX2_ATTRIB_TYPE_32_FLOAT, GX2_ATTRIB_TYPE_32_32_FLOAT,
                                      GX2_ATTRIB_TYPE_32_32_32_FLOAT, GX2_ATTRIB_TYPE_32_32_32_32_FLOAT};
        f = t[a.size] | GX2_ATTRIB_FLAG_SCALED;
    } else if (a.type == GL_UNSIGNED_BYTE || a.type == GL_BYTE) {
        // GX2 has no three-byte format; a 3-component byte attribute reads the 4th byte and ignores it
        static const uint32_t t[5] = {0, GX2_ATTRIB_TYPE_8, GX2_ATTRIB_TYPE_8_8, GX2_ATTRIB_TYPE_8_8_8_8,
                                      GX2_ATTRIB_TYPE_8_8_8_8};
        f = t[a.size];
        if (a.type == GL_BYTE) f |= GX2_ATTRIB_FLAG_SIGNED;
        if (!a.normalized) f |= GX2_ATTRIB_FLAG_SCALED;
    } else if (a.type == GL_UNSIGNED_SHORT || a.type == GL_SHORT) {
        static const uint32_t t[5] = {0, GX2_ATTRIB_TYPE_16, GX2_ATTRIB_TYPE_16_16, GX2_ATTRIB_TYPE_16_16_16_16,
                                      GX2_ATTRIB_TYPE_16_16_16_16};
        f = t[a.size];
        if (a.type == GL_SHORT) f |= GX2_ATTRIB_FLAG_SIGNED;
        if (!a.normalized) f |= GX2_ATTRIB_FLAG_SCALED;
    } else {
        return false;
    }
    *fmt = (GX2AttribFormat)f;
    return true;
}

// ---- shaders ----------------------------------------------------------------

int varRegs(GX2ShaderVarType t, int *elemFloats, bool *isInt) {
    *isInt = false;
    switch (t) {
    case GX2_SHADER_VAR_TYPE_FLOAT: *elemFloats = 1; return 1;
    case GX2_SHADER_VAR_TYPE_FLOAT2: *elemFloats = 2; return 1;
    case GX2_SHADER_VAR_TYPE_FLOAT3: *elemFloats = 3; return 1;
    case GX2_SHADER_VAR_TYPE_FLOAT4: *elemFloats = 4; return 1;
    case GX2_SHADER_VAR_TYPE_FLOAT4X4: *elemFloats = 4; return 4;
    case GX2_SHADER_VAR_TYPE_FLOAT3X3: *elemFloats = 3; return 3;
    case GX2_SHADER_VAR_TYPE_INT: case GX2_SHADER_VAR_TYPE_UINT: case GX2_SHADER_VAR_TYPE_BOOL:
        *elemFloats = 1; *isInt = true; return 1;
    case GX2_SHADER_VAR_TYPE_INT2: *elemFloats = 2; *isInt = true; return 1;
    case GX2_SHADER_VAR_TYPE_INT3: *elemFloats = 3; *isInt = true; return 1;
    case GX2_SHADER_VAR_TYPE_INT4: *elemFloats = 4; *isInt = true; return 1;
    default: *elemFloats = 4; return 1;
    }
}

std::string baseName(const char *n) {
    std::string s(n ? n : "");
    size_t b = s.find('[');
    if (b != std::string::npos) s.resize(b);
    return s;
}

Uniform &uniformNamed(Program &p, const std::string &name) {
    for (Uniform &u : p.uniforms)
        if (u.name == name) return u;
    p.uniforms.emplace_back();
    p.uniforms.back().name = name;
    return p.uniforms.back();
}

void reflect(Program &p) {
    p.uniforms.clear();
    for (int stage = 0; stage < 2; stage++) {
        const GX2UniformVar *vars = stage == 0 ? p.gvs->uniformVars : p.gps->uniformVars;
        uint32_t n = stage == 0 ? p.gvs->uniformVarCount : p.gps->uniformVarCount;
        for (uint32_t i = 0; i < n; i++) {
            Uniform &u = uniformNamed(p, baseName(vars[i].name));
            int ef; bool isInt;
            int er = varRegs(vars[i].type, &ef, &isInt);
            int count = vars[i].count ? (int)vars[i].count : 1;
            u.elemRegs = er; u.elemFloats = ef; u.isInt = isInt;
            if (er * count > u.regs) u.regs = er * count;
            // An array is listed once under its own name and again per element ("name[3]"), each
            // with that element's offset: the array starts at the lowest of them.
            int &off = stage == 0 ? u.vsOffset : u.psOffset;
            if (off < 0 || (int)vars[i].offset < off) off = (int)vars[i].offset;
        }
        const GX2SamplerVar *sv = stage == 0 ? p.gvs->samplerVars : p.gps->samplerVars;
        uint32_t sn = stage == 0 ? p.gvs->samplerVarCount : p.gps->samplerVarCount;
        for (uint32_t i = 0; i < sn; i++) {
            Uniform &u = uniformNamed(p, baseName(sv[i].name));
            (stage == 0 ? u.samplerVs : u.samplerPs) = (int)sv[i].location;
        }
    }
    for (Uniform &u : p.uniforms) u.data.assign((size_t)(u.regs > 0 ? u.regs : 1) * 4, 0);
    if (wkglVerbose())
        for (int stage = 0; stage < 2; stage++) {
            const GX2UniformVar *vars = stage == 0 ? p.gvs->uniformVars : p.gps->uniformVars;
            uint32_t n = stage == 0 ? p.gvs->uniformVarCount : p.gps->uniformVarCount;
            for (uint32_t i = 0; i < n; i++)
                WKLOG("  %s uniform %s type %d count %u offset %u\n", stage ? "ps" : "vs", vars[i].name, (int)vars[i].type,
                      (unsigned)vars[i].count, (unsigned)vars[i].offset);
        }
    if (wkglVerbose()) {
        // how the vertex shader's outputs are wired to the pixel shader's inputs (semantic ids)
        WKLOG("  vs outputs %u:", (unsigned)p.gvs->regs.num_spi_vs_out_id);
        for (int i = 0; i < 10; i++) WKLOG(" %08x", (unsigned)p.gvs->regs.spi_vs_out_id[i]);
        WKLOG("\n  ps inputs %u:", (unsigned)p.gps->regs.num_spi_ps_input_cntl);
        for (uint32_t i = 0; i < p.gps->regs.num_spi_ps_input_cntl && i < 32; i++)
            WKLOG(" %08x", (unsigned)p.gps->regs.spi_ps_input_cntls[i]);
        WKLOG("\n  vs initial values %u loop vars %u, ps initial values %u loop vars %u", (unsigned)p.gvs->initialValueCount,
              (unsigned)p.gvs->loopVarCount, (unsigned)p.gps->initialValueCount, (unsigned)p.gps->loopVarCount);
        for (uint32_t i = 0; i < p.gps->initialValueCount && i < 6; i++)
            WKLOG("\n   ps init @%u = %g %g %g %g", (unsigned)p.gps->initialValues[i].offset, p.gps->initialValues[i].value[0],
                  p.gps->initialValues[i].value[1], p.gps->initialValues[i].value[2], p.gps->initialValues[i].value[3]);
        for (uint32_t i = 0; i < p.gps->loopVarCount && i < 6; i++)
            WKLOG("\n   ps loop @%u = %08x", (unsigned)p.gps->loopVars[i].offset, (unsigned)p.gps->loopVars[i].value);
        WKLOG("\n  vs_out_config %08x ps_in_control_0 %08x\n", (unsigned)p.gvs->regs.spi_vs_out_config,
              (unsigned)p.gps->regs.spi_ps_in_control_0);
    }
    p.clipUniform = -1;
    for (size_t i = 0; i < p.uniforms.size(); i++)
        if (p.uniforms[i].name == "wkgl_clip") p.clipUniform = (int)i;
}

uint64_t fnv1a64(const std::string &a, const std::string &b) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (unsigned char c : a) h = (h ^ c) * 0x100000001B3ull;
    h = (h ^ 0) * 0x100000001B3ull;
    for (unsigned char c : b) h = (h ^ c) * 0x100000001B3ull;
    return h;
}

void dumpMissing(uint64_t hash, const char *ext, const std::string &text) {
    char name[64];
    snprintf(name, sizeof name, "%016llx.%s", (unsigned long long)hash, ext);
    FILE *f = fopen(wk_save_path(name), "w");
    if (!f) return;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

bool loadProgramShaders(Program &p, const std::string &vs, const std::string &fs) {
    uint64_t hash = fnv1a64(vs, fs);
    char rel[64];
    snprintf(rel, sizeof rel, "shaders/%016llx.gsh", (unsigned long long)hash);
    FILE *f = fopen(wk_data_path(rel), "rb");
    if (!f) {
        // Not built in: leave the two sources in the save folder so the build can pick them up
        // (wkgl_shaders.py --file-pair <hash>.vert:<hash>.frag).
        dumpMissing(hash, "vert", vs);
        dumpMissing(hash, "frag", fs);
        char msg[160];
        snprintf(msg, sizeof msg, "no precompiled shader %s; sources written to the save folder", rel);
        p.log = msg;
        WKLOG("%s\n", msg);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> file((size_t)size);
    bool ok = fread(file.data(), 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (ok) {
        p.gvs = WHBGfxLoadGFDVertexShader(0, file.data());
        p.gps = WHBGfxLoadGFDPixelShader(0, file.data());
    }
    if (!p.gvs || !p.gps) {
        p.log = std::string("could not load ") + rel;
        WKLOG("%s\n", p.log.c_str());
        return false;
    }
    p.mode = p.gvs->mode;
    return true;
}

void uploadUniforms(Program &p, bool all) {
    for (Uniform &u : p.uniforms) {
        if (!u.regs || (!all && !u.dirty)) continue;
        if (u.vsOffset >= 0) GX2SetVertexUniformReg((uint32_t)u.vsOffset, (uint32_t)u.regs * 4, u.data.data());
        if (u.psOffset >= 0) GX2SetPixelUniformReg((uint32_t)u.psOffset, (uint32_t)u.regs * 4, u.data.data());
        u.dirty = false;
    }
}

// Writes `count` elements of `comps` components each into a uniform's registers.
void setUniform(GLint loc, int comps, int count, const void *src, bool srcIsInt) {
    Program *p = S.programs.get(S.program);
    if (!p || loc < 0 || loc >= (int)p->uniforms.size()) return;
    Uniform &u = p->uniforms[loc];
    if (u.samplerVs >= 0 || u.samplerPs >= 0) {
        if (srcIsInt) u.unit = *(const GLint *)src;
        return;
    }
    if (!u.regs) return;
    const unsigned char *in = (const unsigned char *)src; // floats or ints: copy the bits, never alias
    for (int e = 0; e < count; e++) {
        int reg = e; // one register per element for scalars and vectors
        if (reg >= u.regs) break;
        for (int c = 0; c < comps && c < 4; c++) {
            uint32_t w;
            memcpy(&w, in + (size_t)(e * comps + c) * 4, 4);
            if (srcIsInt != u.isInt) {
                // GL lets ints be set on float uniforms only through the matching call, but
                // samplers and bools arrive as ints: convert rather than reinterpret.
                if (srcIsInt) { float f = (float)(GLint)w; memcpy(&w, &f, 4); }
                else { float f; memcpy(&f, &w, 4); w = (uint32_t)(GLint)f; }
            }
            u.data[(size_t)reg * 4 + c] = w;
        }
    }
    u.dirty = true;
}

// ---- textures -----------------------------------------------------------------

GX2TexClampMode clampMode(GLenum w) {
    switch (w) {
    case GL_CLAMP_TO_EDGE: return GX2_TEX_CLAMP_MODE_CLAMP;
    case GL_MIRRORED_REPEAT: return GX2_TEX_CLAMP_MODE_MIRROR;
    default: return GX2_TEX_CLAMP_MODE_WRAP;
    }
}

void refreshSampler(Texture &t) {
    if (!t.samplerDirty) return;
    t.samplerDirty = false;
    bool minLinear = t.minFilter == GL_LINEAR || t.minFilter == GL_LINEAR_MIPMAP_LINEAR || t.minFilter == GL_LINEAR_MIPMAP_NEAREST;
    GX2InitSampler(&t.sampler, GX2_TEX_CLAMP_MODE_CLAMP, GX2_TEX_XY_FILTER_MODE_LINEAR);
    GX2InitSamplerClamping(&t.sampler, clampMode(t.wrapS), clampMode(t.wrapT), GX2_TEX_CLAMP_MODE_CLAMP);
    GX2InitSamplerXYFilter(&t.sampler, t.magFilter == GL_LINEAR ? GX2_TEX_XY_FILTER_MODE_LINEAR : GX2_TEX_XY_FILTER_MODE_POINT,
                           minLinear ? GX2_TEX_XY_FILTER_MODE_LINEAR : GX2_TEX_XY_FILTER_MODE_POINT, GX2_TEX_ANISO_RATIO_NONE);
    // Mip levels exist only after glGenerateMipmap; until then a mipmap min filter samples
    // the base level (desktop GL would call the texture incomplete and give black).
    int levels = (int)t.tex.surface.mipLevels;
    GX2TexMipFilterMode mip = GX2_TEX_MIP_FILTER_MODE_NONE;
    if (levels > 1) {
        if (t.minFilter == GL_LINEAR_MIPMAP_LINEAR || t.minFilter == GL_NEAREST_MIPMAP_LINEAR) mip = GX2_TEX_MIP_FILTER_MODE_LINEAR;
        else if (t.minFilter == GL_LINEAR_MIPMAP_NEAREST || t.minFilter == GL_NEAREST_MIPMAP_NEAREST) mip = GX2_TEX_MIP_FILTER_MODE_POINT;
    }
    GX2InitSamplerZMFilter(&t.sampler, GX2_TEX_Z_FILTER_MODE_NONE, mip);
    GX2InitSamplerLOD(&t.sampler, 0.0f, mip == GX2_TEX_MIP_FILTER_MODE_NONE ? 0.0f : (float)(levels - 1), 0.0f);
    GX2InitSamplerDepthCompare(&t.sampler, t.compareMode == GL_COMPARE_REF_TO_TEXTURE ? compareFunc(t.compareFunc)
                                                                                      : GX2_COMPARE_FUNC_NEVER);
}

void bindTextures(Program &p) {
    for (Uniform &u : p.uniforms) {
        if (u.samplerPs < 0 && u.samplerVs < 0) continue;
        if (u.unit < 0 || u.unit >= MAX_UNITS) continue;
        Texture *t = S.textures.get(S.unitTex[u.unit]);
        if (!t || !t->allocated) continue;
        refreshSampler(*t);
        t->drawnTag = curTag();
        if (u.samplerPs >= 0) {
            GX2SetPixelTexture(&t->tex, (uint32_t)u.samplerPs);
            GX2SetPixelSampler(&t->sampler, (uint32_t)u.samplerPs);
        }
        if (u.samplerVs >= 0) {
            GX2SetVertexTexture(&t->tex, (uint32_t)u.samplerVs);
            GX2SetVertexSampler(&t->sampler, (uint32_t)u.samplerVs);
        }
    }
}

// ---- drawing ----------------------------------------------------------------

void applyState() {
    // OpenGL puts row 0 of a framebuffer at the bottom, GX2 at the top. The
    // screen is drawn GX2's way (viewport Y mirrored). Framebuffer objects are
    // drawn upside down instead (wkgl_clip flips Y in the vertex shader), so a
    // texture rendered here samples exactly as it would in OpenGL.
    bool toTexture = S.fbo != 0;
    if (S.dirtyViewport) {
        int tw, th;
        targetSize(&tw, &th);
        // the screen's coordinates are the game's (FB_W x FB_H), drawn at RT_W x RT_H
        float kx = toTexture ? 1.0f : (float)RT_W / (float)FB_W, ky = toTexture ? 1.0f : (float)RT_H / (float)FB_H;
        float vy = toTexture ? (float)S.vp[1] : (float)(FB_H - (S.vp[1] + S.vp[3])) * ky;
        GX2SetViewport((float)S.vp[0] * kx, vy, (float)S.vp[2] * kx, (float)S.vp[3] * ky, 0.0f, 1.0f);
        if (S.scissorTest) {
            int sx = (int)((float)S.scissor[0] * kx + 0.5f), sw = (int)((float)S.scissor[2] * kx + 0.5f);
            int sh = (int)((float)S.scissor[3] * ky + 0.5f);
            int sy = toTexture ? S.scissor[1] : (int)((float)(FB_H - (S.scissor[1] + S.scissor[3])) * ky + 0.5f);
            if (sx < 0) { sw += sx; sx = 0; }
            if (sy < 0) { sh += sy; sy = 0; }
            if (sx + sw > tw) sw = tw - sx;
            if (sy + sh > th) sh = th - sy;
            GX2SetScissor((uint32_t)sx, (uint32_t)sy, (uint32_t)(sw > 0 ? sw : 0), (uint32_t)(sh > 0 ? sh : 0));
        } else {
            GX2SetScissor(0, 0, (uint32_t)tw, (uint32_t)th);
        }
        S.dirtyViewport = false;
    }
    if (S.dirtyRaster) {
        GX2SetDepthOnlyControl(S.depthTest, S.depthTest && S.depthMask, compareFunc(S.depthFunc));
        unsigned mask = curColor() ? S.colorMask : 0; // per channel (glColorMask), none behind depth-only framebuffers
        GX2SetColorControl(GX2_LOGIC_OP_COPY, S.blend ? 0xFF : 0, FALSE, mask != 0);
        GX2SetTargetChannelMasks((GX2ChannelMask)mask, (GX2ChannelMask)0, (GX2ChannelMask)0,
                                 (GX2ChannelMask)0, (GX2ChannelMask)0, (GX2ChannelMask)0, (GX2ChannelMask)0, (GX2ChannelMask)0);
        bool sepAlpha = S.blendSrcA != S.blendSrc || S.blendDstA != S.blendDst || S.blendEqA != S.blendEq;
        GX2SetBlendControl(GX2_RENDER_TARGET_0, blendMode(S.blendSrc), blendMode(S.blendDst), blendCombine(S.blendEq),
                           sepAlpha, blendMode(S.blendSrcA), blendMode(S.blendDstA), blendCombine(S.blendEqA));
        if (S.blendConstDirty) {
            GX2SetBlendConstantColor(S.blendConst[0], S.blendConst[1], S.blendConst[2], S.blendConst[3]);
            S.blendConstDirty = false;
        }
        bool cf = S.cull && (S.cullFace == GL_FRONT || S.cullFace == GL_FRONT_AND_BACK);
        bool cb = S.cull && (S.cullFace == GL_BACK || S.cullFace == GL_FRONT_AND_BACK);
        bool ccw = (S.frontFace == GL_CCW) != toTexture; // the Y flip reverses winding
        GX2SetPolygonControl(ccw ? GX2_FRONT_FACE_CCW : GX2_FRONT_FACE_CW, cf, cb, FALSE,
                             GX2_POLYGON_MODE_TRIANGLE, GX2_POLYGON_MODE_TRIANGLE, S.polyOffset, S.polyOffset, FALSE);
        GX2SetPolygonOffset(S.polyUnits, S.polyFactor, S.polyUnits, S.polyFactor, 0.0f);
        S.dirtyRaster = false;
    }
}

bool prepareDraw() {
    Program *p = S.programs.get(S.program);
    if (!S.ready || S.background || !p || !p->linked) return false;
    if (S.dbg.nodraw || (S.dbg.nofbo && S.fbo)) return false;
    VertexArray *vao = curVao();
    applyState();
    if (S.dbg.tiny) {
        GX2SetScissor(0, 0, 8, 8);
        S.dirtyViewport = true; // the real scissor comes back when the switch is turned off
    }

    FetchBinding &fb = p->fetch;
    if (!fb.fs || fb.vao != S.vao || fb.vaoSerial != vao->serial) {
        GX2AttribStream streams[MAX_ATTRIBS];
        int slotAttrib[MAX_ATTRIBS];
        std::vector<uint32_t> key;
        int n = 0;
        for (uint32_t i = 0; i < p->gvs->attribVarCount && n < MAX_ATTRIBS; i++) {
            uint32_t loc = p->gvs->attribVars[i].location;
            if (loc >= MAX_ATTRIBS || !vao->attribs[loc].enabled) continue;
            const Attrib &a = vao->attribs[loc];
            GX2AttribStream &s = streams[n];
            memset(&s, 0, sizeof s);
            if (!attribFormat(a, &s.format, &s.mask)) {
                WKLOG("unsupported vertex attribute type 0x%x size %d\n", a.type, a.size);
                continue;
            }
            s.location = loc;
            s.buffer = (uint32_t)n;
            s.offset = 0;
            s.type = a.divisor ? GX2_ATTRIB_INDEX_PER_INSTANCE : GX2_ATTRIB_INDEX_PER_VERTEX;
            s.aluDivisor = a.divisor;
            s.endianSwap = GX2_ENDIAN_SWAP_DEFAULT;
            slotAttrib[n] = (int)loc;
            key.insert(key.end(), {loc, (uint32_t)s.format, s.mask, a.divisor});
            n++;
        }
        FetchShader *&fs = S.fetchCache[key];
        if (!fs) {
            fs = new FetchShader();
            uint32_t size = GX2CalcFetchShaderSizeEx((uint32_t)n, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
            fs->program = gpuAlloc(size, GX2_SHADER_PROGRAM_ALIGNMENT);
            GX2InitFetchShaderEx(&fs->shader, (uint8_t *)fs->program, (uint32_t)n, streams, GX2_FETCH_SHADER_TESSELLATION_NONE,
                                 GX2_TESSELLATION_MODE_DISCRETE);
            GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, fs->program, size);
            fs->count = n;
            memcpy(fs->slotAttrib, slotAttrib, sizeof slotAttrib);
            S.st.fetchBuilds++;
        }
        fb.fs = fs; fb.vao = S.vao; fb.vaoSerial = vao->serial;
    }
    FetchShader &fs = *fb.fs;

    bool switched = S.lastProgram != S.program;
    if (switched) {
        GX2SetShaderMode(p->mode);
        GX2SetVertexShader(p->gvs);
        GX2SetPixelShader(p->gps);
        S.lastProgram = S.program;
    }
    if (S.lastFetch != &fs) {
        GX2SetFetchShader(&fs.shader);
        S.lastFetch = &fs;
        S.st.fetchSwitches++;
    }
    if (p->clipUniform >= 0) {
        Uniform &c = p->uniforms[p->clipUniform];
        float want = S.fbo ? -1.0f : 1.0f, have;
        memcpy(&have, &c.data[0], 4);
        if (have != want) { memcpy(&c.data[0], &want, 4); c.dirty = true; }
    }
    uploadUniforms(*p, switched);
    bindTextures(*p);
    if (wkglVerbose() && p->verboseDraws < 2 && S.frame > 120) {
        // the uniform values behind a program's first two draws after start-up
        p->verboseDraws++;
        for (Uniform &u : p->uniforms) {
            float f[4] = {0, 0, 0, 0};
            if (u.regs) memcpy(f, u.data.data(), sizeof f);
            WKLOG("  draw %u %s = %g %g %g %g (vs %d ps %d regs %d unit %d)\n", (unsigned)S.program, u.name.c_str(), f[0], f[1],
                  f[2], f[3], u.vsOffset, u.psOffset, u.regs, u.unit);
        }
    }

    for (int i = 0; i < fs.count; i++) {
        const Attrib &a = vao->attribs[fs.slotAttrib[i]];
        Buffer *b = S.buffers.get(a.buffer);
        if (!b || !b->data || a.offset >= b->size) return false;
        int elem = a.type == GL_FLOAT ? 4 * a.size : (a.type == GL_UNSIGNED_SHORT || a.type == GL_SHORT ? 2 * a.size : a.size);
        uint32_t stride = a.stride ? (uint32_t)a.stride : (uint32_t)elem;
        GX2SetAttribBuffer((uint32_t)i, (uint32_t)(b->size - a.offset), stride, (uint8_t *)b->data + a.offset);
        b->drawnTag = curTag();
    }
    return true;
}

GX2PrimitiveMode primitive(GLenum mode) {
    switch (mode) {
    case GL_LINES: return GX2_PRIMITIVE_MODE_LINES;
    case GL_LINE_STRIP: return GX2_PRIMITIVE_MODE_LINE_STRIP;
    case GL_TRIANGLE_STRIP: return GX2_PRIMITIVE_MODE_TRIANGLE_STRIP;
    case GL_TRIANGLE_FAN: return GX2_PRIMITIVE_MODE_TRIANGLE_FAN;
    case GL_POINTS: return GX2_PRIMITIVE_MODE_POINTS;
    default: return GX2_PRIMITIVE_MODE_TRIANGLES;
    }
}

// After each frame's DrawDone: count it, read the switches set from the PC, and with
// `remote set stats 1` log one line every 5 s.
void frameStats() {
    S.dbg.stats = wk_remote_knob("stats");
    S.dbg.tiny = wk_remote_knob("tiny");
    S.dbg.nofbo = wk_remote_knob("nofbo");
    S.dbg.nodraw = wk_remote_knob("nodraw");
    S.dbg.fullsync = wk_remote_knob("fullsync");
    OSTime now = OSGetSystemTime();
    if (S.frameT0) S.st.cpuNs += OSTicksToNanoseconds(now - S.frameT0);
    S.frameT0 = now;
    if (!S.dbg.stats) {
        S.st = {};
        S.statT0 = now;
        return;
    }
    if (!S.frameTs) {
        S.frameTs = (uint64_t *)gpuAlloc(128, 64);
        if (S.frameTs) { memset(S.frameTs, 0, 128); DCFlushRange(S.frameTs, 128); }
    } else if (S.completed) {
        uint64_t *ts = frameStamps(S.completed); // the newest frame the GPU has finished
        DCInvalidateRange(ts, 64);
        uint64_t a = ts[0], b = ts[1];
        bool ok = a != WKGL_NO_TIMESTAMP && b != WKGL_NO_TIMESTAMP && a != WKGL_BAD_TIMESTAMP && b != WKGL_BAD_TIMESTAMP;
        if (ok) S.st.gpuNs += gpuTicksToNs(a, b);
    }
    S.st.frames++;
    if (OSTicksToMilliseconds(now - S.statT0) < 5000 || !S.st.frames) return;
    double n = (double)S.st.frames;
    wk_log("wkgl %dx%d: %.1f fps, frame %.1f ms, GPU %.1f ms, %.0f draws, %.0fk verts, fetch shaders %u (+%.0f built), "
           "%.0f switches%s%s%s%s",
           RT_W, RT_H, n * 1e9 / (double)S.st.cpuNs, (double)S.st.cpuNs / n / 1e6, (double)S.st.gpuNs / n / 1e6,
           S.st.draws / n, (double)S.st.verts / n / 1000, (unsigned)S.fetchCache.size(), S.st.fetchBuilds / n,
           S.st.fetchSwitches / n, S.dbg.tiny ? " [tiny]" : "", S.dbg.nofbo ? " [nofbo]" : "", S.dbg.nodraw ? " [nodraw]" : "",
           S.dbg.fullsync ? " [fullsync]" : "");
    S.st = {};
    S.statT0 = now;
}

} // namespace

// ---- SDL glue -----------------------------------------------------------------

namespace {

int SDLCALL appStateWatch(void *, SDL_Event *e) {
    switch (e->type) {
    case SDL_APP_WILLENTERBACKGROUND:
        // The console is about to take the GPU and MEM1: let the frame still queued
        // finish, then give the render targets back (SDL destroys the MEM1 heap).
        if (!S.background && S.ready) {
            GX2DrawDone();
            S.completed = curTag();
            freeSurfaceBuffers();
        }
        // fall through
    case SDL_APP_DIDENTERBACKGROUND:
    case SDL_APP_TERMINATING:
        if (!S.background) WKLOG("entering background: drawing stops\n");
        S.background = true;
        break;
    case SDL_APP_DIDENTERFOREGROUND:
        if (S.background) {
            WKLOG("back in foreground\n");
            S.background = false;
            S.prevSubmit = 0;
            if (S.ready) {
                if (!S.color.surface.image) initSurfaceBuffers(); // MEM1 is ours again (SDL rebuilt its heap)
                bindTargets(); // the HOME menu used the GPU in between
            }
        }
        break;
    default:
        break;
    }
    return 0;
}

// Draw at height h (keeping the screen's shape), at most the screen's own; 0 = the screen's.
void renderHeight(int h) {
    if (h <= 0 || h >= FB_H) { RT_W = FB_W; RT_H = FB_H; return; }
    if (h < 360) h = 360;
    RT_H = h;
    RT_W = (FB_W * h / FB_H + 7) & ~7;
}

// Change the drawing size between frames (`remote set res H`): the GPU is idle here.
// Rebuild the screen's targets between frames for a new height or sample count
// (`remote set res H`, `remote set aa N`).
void rebuildTargets(int h, int aa) {
    int ow = RT_W, oh = RT_H, oaa = S.aa;
    if (h >= 0) renderHeight(h);
    if (aa >= 0) S.aa = aa >= 4 ? 4 : aa >= 2 ? 2 : 1;
    if (RT_W == ow && RT_H == oh && S.aa == oaa) return;
    GX2DrawDone();
    S.completed = S.frame + 1;
    freeSurfaceBuffers();
    initSurfaceBuffers();
    S.dirtyViewport = true;
}

void chooseResolution() {
    static bool done = false;
    if (done) return;
    done = true;
    FILE *f = fopen(wk_data_path("wkgl-720p"), "rb");
    if (f) { fclose(f); FB_W = RT_W = 1280; FB_H = RT_H = 720; return; }
    SDL_DisplayMode m;
    if (SDL_GetCurrentDisplayMode(0, &m) == 0 && m.w >= 640 && m.h >= 360) { FB_W = m.w; FB_H = m.h; }
    RT_W = FB_W; RT_H = FB_H;
    f = fopen(wk_data_path("wkgl-aa"), "rb"); // samples per pixel: 2 or 4
    if (f) {
        int n = 1;
        if (fscanf(f, "%d", &n) == 1) S.aa = n >= 4 ? 4 : n >= 2 ? 2 : 1;
        fclose(f);
    }
    f = fopen(wk_data_path("wkgl-res"), "rb");
    if (f) {
        int h = 0;
        if (fscanf(f, "%d", &h) == 1) renderHeight(h);
        fclose(f);
    }
}

} // namespace

extern "C" {

SDL_Window *wkgl_SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags) {
    (void)w; (void)h;
    chooseResolution(); // the window matches what is drawn, so touch coordinates line up
    flags &= ~(Uint32)(SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    return SDL_CreateWindow(title, x, y, FB_W, FB_H, flags);
}

SDL_GLContext wkgl_SDL_GL_CreateContext(SDL_Window *window) {
    (void)window;
    if (S.ready) return (SDL_GLContext)&S;
    chooseResolution();
    S.vp[2] = FB_W; S.vp[3] = FB_H;
    S.scissor[2] = FB_W; S.scissor[3] = FB_H;
    initSurfaceBuffers();
    S.ctx = (GX2ContextState *)gpuAlloc(sizeof(GX2ContextState), GX2_CONTEXT_STATE_ALIGNMENT);
    if (!S.ctx || !S.color.surface.image || !S.depth.surface.image) return nullptr;
    GX2SetupContextStateEx(S.ctx, TRUE);
    bindTargets();
    GX2SetSwapInterval(1);
    S.ready = true;
    SDL_AddEventWatch(appStateWatch, nullptr);
    wk_log("wkgl: screen %dx%d, drawing at %dx%d", FB_W, FB_H, RT_W, RT_H);
    return (SDL_GLContext)&S;
}

void wkgl_SDL_GL_DeleteContext(SDL_GLContext) {}
int wkgl_SDL_GL_MakeCurrent(SDL_Window *, SDL_GLContext) { return 0; }
int wkgl_SDL_GL_SetAttribute(SDL_GLattr, int) { return 0; }
int wkgl_SDL_GL_GetAttribute(SDL_GLattr attr, int *value) {
    if (value) *value = attr == SDL_GL_DEPTH_SIZE ? 24 : (attr == SDL_GL_DOUBLEBUFFER ? 1 : 0);
    return 0;
}
int wkgl_SDL_GL_SetSwapInterval(int interval) {
    S.swapInterval = interval ? 1 : 0;
    if (S.ready && !S.background) GX2SetSwapInterval((uint32_t)S.swapInterval);
    return 0;
}
void wkgl_SDL_GL_GetDrawableSize(SDL_Window *, int *w, int *h) { if (w) *w = FB_W; if (h) *h = FB_H; }
void wkgl_SDL_GetWindowSize(SDL_Window *, int *w, int *h) { if (w) *w = FB_W; if (h) *h = FB_H; }
GL_APICALL void GL_APIENTRY glGetQueryObjectui64vEXT(GLuint id, GLenum pname, GLuint64 *out);
// Extension entry points: the games link the core ones directly.
void *wkgl_SDL_GL_GetProcAddress(const char *name) {
    if (name && !strcmp(name, "glGetQueryObjectui64vEXT")) return (void *)&glGetQueryObjectui64vEXT;
    return nullptr;
}

void wkgl_SDL_GL_SwapWindow(SDL_Window *) {
    if (!S.ready) return;
    if (wk_exiting()) {
        static int n;
        if (n++ < 5) wk_log("wkgl: swap while closing (background %d)", (int)S.background);
    }
    if (S.background) {
        // Nothing may reach the GPU or the screen. Keep the game's loop (and with it the
        // event pump that answers the console) running at about the display rate.
        OSSleepTicks(OSMillisecondsToTicks(16));
        return;
    }
    if (wk_remote_capture_wanted()) {
        // The colour buffer is tiled: copy it into a linear surface the CPU can read.
        static GX2Surface lin;
        if ((int)lin.width != RT_W || (int)lin.height != RT_H || !lin.image) {
            retire(lin.image);
            initSurface(lin, RT_W, RT_H, GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, GX2_SURFACE_USE_TEXTURE,
                        GX2_TILE_MODE_LINEAR_ALIGNED);
            lin.image = gpuAlloc(lin.imageSize, lin.alignment);
        }
        if (lin.image) {
            if (S.color.aaBuffer) GX2ResolveAAColorBuffer(&S.color, &S.resolve.surface, 0, 0);
            GX2CopySurface(&shownBuffer()->surface, 0, 0, &lin, 0, 0);
            GX2DrawDone();
            GX2Invalidate(GX2_INVALIDATE_MODE_CPU, lin.image, lin.imageSize);
            wk_remote_capture_submit((const unsigned char *)lin.image, RT_W, RT_H, (int)lin.pitch * 4);
        }
        GX2SetContextState(S.ctx);
    }
    unsigned tag = curTag();
    if (S.color.aaBuffer) GX2ResolveAAColorBuffer(&S.color, &S.resolve.surface, 0, 0);
    if (S.frameTs) GX2SampleBottomGPUCycle(&frameStamps(tag)[1]);
    GX2CopyColorBufferToScanBuffer(shownBuffer(), GX2_SCAN_TARGET_TV);
    GX2CopyColorBufferToScanBuffer(shownBuffer(), GX2_SCAN_TARGET_DRC);
    GX2SwapScanBuffers();
    GX2Flush();
    OSTime submitted = GX2GetLastSubmittedTimeStamp();
    if (S.dbg.fullsync) {
        // the old way: wait for this frame, then for its flip (CPU and GPU take turns)
        GX2DrawDone();
        S.completed = tag;
    } else {
        // The GPU goes on drawing this frame while the game builds the next one: wait
        // only for the previous frame, so at most one frame is queued.
        if (S.prevSubmit) GX2WaitTimeStamp(S.prevSubmit);
        S.completed = tag - 1;
    }
    S.prevSubmit = submitted;
    frameStats();
    if (!S.scanEnabled) {
        GX2SetTVEnable(TRUE);
        GX2SetDRCEnable(TRUE);
        S.scanEnabled = true;
    }
    if (S.swapInterval) {
        if (S.dbg.fullsync) {
            GX2WaitForFlip();
        } else {
            // never more than one flip waiting for the display
            uint32_t swaps = 0, flips = 0;
            OSTime lastFlip, lastVsync;
            GX2GetSwapStatus(&swaps, &flips, &lastFlip, &lastVsync);
            if (swaps - flips > 1) GX2WaitForFlip();
        }
    }
    S.frame++;
    // every frame before the last has finished on the GPU: storage retired two swaps
    // ago is free to go
    for (void *p : S.retired[2]) free(p);
    S.retired[2].swap(S.retired[1]);
    S.retired[1].swap(S.retired[0]);
    S.retired[0].clear();
    int res = wk_remote_knob("res"), aa = wk_remote_knob("aa");
    if (res != S.lastRes || aa != S.lastAa) {
        rebuildTargets(res != S.lastRes ? res : -1, aa != S.lastAa ? aa : -1);
        S.lastRes = res; S.lastAa = aa;
    }
    bindTargets();
    if (S.frameTs) { // marks where the next frame's GPU work starts
        uint64_t *ts = frameStamps(curTag()); // last used two frames ago: finished
        ts[0] = ts[1] = WKGL_NO_TIMESTAMP;
        DCFlushRange(ts, 64);
        GX2SampleBottomGPUCycle(&ts[0]);
    }
}

// ---- GL: errors, strings, state ---------------------------------------------

GL_APICALL GLenum GL_APIENTRY glGetError(void) { GLenum e = S.error; S.error = GL_NO_ERROR; return e; }

GL_APICALL const GLubyte *GL_APIENTRY glGetString(GLenum name) {
    switch (name) {
    case GL_VENDOR: return (const GLubyte *)"wiiukit";
    case GL_RENDERER: return (const GLubyte *)"wkgl on GX2 (Wii U)";
    case GL_VERSION: return (const GLubyte *)"OpenGL ES 3.0 wkgl";
    case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte *)"OpenGL ES GLSL ES 3.00";
    case GL_EXTENSIONS: return (const GLubyte *)"GL_EXT_disjoint_timer_query";
    default: return (const GLubyte *)"";
    }
}

static void setCap(GLenum cap, bool on) {
    switch (cap) {
    case GL_DEPTH_TEST: S.depthTest = on; break;
    case GL_BLEND: S.blend = on; break;
    case GL_CULL_FACE: S.cull = on; break;
    case GL_POLYGON_OFFSET_FILL: S.polyOffset = on; break;
    case GL_SCISSOR_TEST: S.scissorTest = on; S.dirtyViewport = true; return;
    default: return;
    }
    S.dirtyRaster = true;
}
GL_APICALL void GL_APIENTRY glEnable(GLenum cap) { setCap(cap, true); }
GL_APICALL void GL_APIENTRY glDisable(GLenum cap) { setCap(cap, false); }
GL_APICALL void GL_APIENTRY glDepthFunc(GLenum f) { S.depthFunc = f; S.dirtyRaster = true; }
GL_APICALL void GL_APIENTRY glDepthMask(GLboolean m) { S.depthMask = m; S.dirtyRaster = true; }
GL_APICALL void GL_APIENTRY glBlendFunc(GLenum s, GLenum d) {
    S.blendSrc = S.blendSrcA = s; S.blendDst = S.blendDstA = d; S.dirtyRaster = true;
}
GL_APICALL void GL_APIENTRY glBlendFuncSeparate(GLenum s, GLenum d, GLenum sa, GLenum da) {
    S.blendSrc = s; S.blendDst = d; S.blendSrcA = sa; S.blendDstA = da; S.dirtyRaster = true;
}
GL_APICALL void GL_APIENTRY glBlendEquation(GLenum eq) { S.blendEq = S.blendEqA = eq; S.dirtyRaster = true; }
GL_APICALL void GL_APIENTRY glBlendEquationSeparate(GLenum eq, GLenum eqA) {
    S.blendEq = eq; S.blendEqA = eqA; S.dirtyRaster = true;
}
GL_APICALL void GL_APIENTRY glBlendColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    S.blendConst[0] = r; S.blendConst[1] = g; S.blendConst[2] = b; S.blendConst[3] = a;
    S.blendConstDirty = true; S.dirtyRaster = true;
}
GL_APICALL void GL_APIENTRY glCullFace(GLenum m) { S.cullFace = m; S.dirtyRaster = true; }
GL_APICALL void GL_APIENTRY glFrontFace(GLenum m) { S.frontFace = m; S.dirtyRaster = true; }
GL_APICALL void GL_APIENTRY glPolygonOffset(GLfloat factor, GLfloat units) {
    S.polyFactor = factor; S.polyUnits = units; S.dirtyRaster = true;
}
GL_APICALL void GL_APIENTRY glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    S.vp[0] = x; S.vp[1] = y; S.vp[2] = w; S.vp[3] = h; S.dirtyViewport = true;
}
GL_APICALL void GL_APIENTRY glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    S.clearColor[0] = r; S.clearColor[1] = g; S.clearColor[2] = b; S.clearColor[3] = a;
}
GL_APICALL void GL_APIENTRY glClear(GLbitfield mask) {
    if (!S.ready || S.background) return;
    GX2ColorBuffer *c = curColor();
    GX2DepthBuffer *d = curDepth();
    if ((mask & GL_COLOR_BUFFER_BIT) && c)
        GX2ClearColor(c, S.clearColor[0], S.clearColor[1], S.clearColor[2], S.clearColor[3]);
    if ((mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) && d)
        GX2ClearDepthStencilEx(d, S.clearDepth, 0, GX2_CLEAR_FLAGS_BOTH);
    bindTargets(); // GX2 clears disturb the context state
}
GL_APICALL void GL_APIENTRY glClearDepthf(GLfloat d) { S.clearDepth = d; }
GL_APICALL void GL_APIENTRY glScissor(GLint x, GLint y, GLsizei w, GLsizei h) {
    S.scissor[0] = x; S.scissor[1] = y; S.scissor[2] = w; S.scissor[3] = h; S.dirtyViewport = true;
}
GL_APICALL void GL_APIENTRY glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    S.colorMask = (r ? 1 : 0) | (g ? 2 : 0) | (b ? 4 : 0) | (a ? 8 : 0); S.dirtyRaster = true;
}
GL_APICALL void GL_APIENTRY glFlush(void) { if (S.ready && !S.background) GX2Flush(); }
GL_APICALL void GL_APIENTRY glFinish(void) { if (S.ready && !S.background) GX2DrawDone(); }
GL_APICALL void GL_APIENTRY glPixelStorei(GLenum pname, GLint v) { if (pname == GL_UNPACK_ALIGNMENT) S.unpackAlign = v; }
GL_APICALL void GL_APIENTRY glGetIntegerv(GLenum pname, GLint *out) {
    switch (pname) {
    case GL_MAX_TEXTURE_SIZE: *out = 8192; break;
    case GL_VIEWPORT: for (int i = 0; i < 4; i++) out[i] = S.vp[i]; break;
    case GL_FRAMEBUFFER_BINDING: *out = (GLint)S.fbo; break;
    case GL_NUM_EXTENSIONS: *out = 0; break;
    case WKGL_GPU_DISJOINT: *out = S.disjoint; S.disjoint = false; break;
    default: *out = 0; break;
    }
}
// Pixel read-back is used by the games only for screenshots and tooling: it returns black.
GL_APICALL void GL_APIENTRY glReadPixels(GLint, GLint, GLsizei w, GLsizei h, GLenum format, GLenum, void *out) {
    if (out && w > 0 && h > 0) memset(out, 0, (size_t)w * (size_t)h * (format == GL_RGBA ? 4 : format == GL_RGB ? 3 : 1));
}
GL_APICALL void GL_APIENTRY glReadBuffer(GLenum) {}
GL_APICALL void GL_APIENTRY glDrawBuffers(GLsizei, const GLenum *) {}
GL_APICALL void GL_APIENTRY glInvalidateFramebuffer(GLenum, GLsizei, const GLenum *) {}

// ---- GL: textures -------------------------------------------------------------

GL_APICALL void GL_APIENTRY glGenTextures(GLsizei n, GLuint *out) { for (GLsizei i = 0; i < n; i++) out[i] = S.textures.add(); }
GL_APICALL void GL_APIENTRY glDeleteTextures(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) {
        Texture *t = S.textures.get(ids[i]);
        if (!t) continue;
        retire(t->tex.surface.image); // mip levels live in the same block
        S.textures.remove(ids[i]);
    }
}
GL_APICALL void GL_APIENTRY glActiveTexture(GLenum unit) {
    int u = (int)unit - GL_TEXTURE0;
    if (u >= 0 && u < MAX_UNITS) S.activeUnit = u;
}
GL_APICALL void GL_APIENTRY glBindTexture(GLenum target, GLuint id) {
    if (target == GL_TEXTURE_2D) S.unitTex[S.activeUnit] = id;
}
GL_APICALL void GL_APIENTRY glTexParameteri(GLenum target, GLenum pname, GLint v) {
    Texture *t = target == GL_TEXTURE_2D ? S.textures.get(S.unitTex[S.activeUnit]) : nullptr;
    if (!t) return;
    switch (pname) {
    case GL_TEXTURE_MIN_FILTER: t->minFilter = (GLenum)v; break;
    case GL_TEXTURE_MAG_FILTER: t->magFilter = (GLenum)v; break;
    case GL_TEXTURE_WRAP_S: t->wrapS = (GLenum)v; break;
    case GL_TEXTURE_WRAP_T: t->wrapT = (GLenum)v; break;
    case GL_TEXTURE_COMPARE_MODE: t->compareMode = (GLenum)v; break;
    case GL_TEXTURE_COMPARE_FUNC: t->compareFunc = (GLenum)v; break;
    default: return;
    }
    t->samplerDirty = true;
}
// Mip levels for a CPU-written (linear) texture: a 2x2 box filter per level, written into a
// mipmap block laid out the way GX2CalcSurfaceSizeAndAlignment describes it (level 1 first,
// level n at mipLevelOffset[n - 1]). Render-target textures (tiled) are not handled.
GL_APICALL void GL_APIENTRY glGenerateMipmap(GLenum target) {
    Texture *t = target == GL_TEXTURE_2D ? S.textures.get(S.unitTex[S.activeUnit]) : nullptr;
    if (!t || !t->allocated) return;
    if (!t->cpuWritable) {
        static bool said;
        if (!said) { said = true; WKLOG("glGenerateMipmap on a render-target texture is not supported\n"); }
        return;
    }
    GX2Surface &s = t->tex.surface;
    int w = (int)s.width, h = (int)s.height, levels = 1;
    for (int lw = w, lh = h; lw > 1 || lh > 1; lw = lw > 1 ? lw / 2 : 1, lh = lh > 1 ? lh / 2 : 1) levels++;
    if (levels < 2) return;
    if (inFlight(t->drawnTag)) gpuIdle();
    if ((int)s.mipLevels != levels || !s.mipmaps) {
        // The texture moves to one new block holding level 0 and, at mipLevelOffset[0], the
        // chain: GX2's own layout, and a fresh address rather than a texture that changes
        // its level count in place (Cemu's texture cache keys on both).
        GX2Surface n = s;
        n.mipLevels = (uint32_t)levels;
        n.image = n.mipmaps = nullptr;
        GX2CalcSurfaceSizeAndAlignment(&n);
        if (n.pitch != s.pitch || n.imageSize < s.imageSize || n.mipLevels < 2 || !n.mipmapSize ||
            n.mipLevelOffset[0] < n.imageSize) {
            WKLOG("glGenerateMipmap: unexpected layout for %dx%d (levels %u, mipmap bytes %u)\n", w, h, n.mipLevels, n.mipmapSize);
            return;
        }
        uint8_t *block = (uint8_t *)gpuAlloc(n.mipLevelOffset[0] + n.mipmapSize, n.alignment);
        if (!block) return;
        memcpy(block, s.image, s.imageSize);
        n.image = block;
        n.mipmaps = block + n.mipLevelOffset[0];
        retire(s.image); // the old block (and old chain, if the size changed)
        s = n;
        invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, s.image, s.imageSize);
        levels = (int)s.mipLevels;
        t->tex.viewNumMips = s.mipLevels;
        GX2InitTextureRegs(&t->tex);
        t->samplerDirty = true;
        for (Framebuffer *f : S.framebuffers.items) if (f) f->dirty = true;
    }
    int bpp = s.format == GX2_SURFACE_FORMAT_UNORM_R8 ? 1 : 4;
    const uint8_t *src = (const uint8_t *)s.image;
    int sw = w, sh = h;
    size_t spitch = (size_t)s.pitch * (size_t)bpp;
    for (int level = 1; level < levels; level++) {
        int dw = sw > 1 ? sw / 2 : 1, dh = sh > 1 ? sh / 2 : 1;
        GX2Surface lv;
        initSurface(lv, dw, dh, s.format, s.use, s.tileMode); // this level's own pitch
        size_t dpitch = (size_t)lv.pitch * (size_t)bpp;
        uint8_t *dst = (uint8_t *)s.mipmaps + (level == 1 ? 0 : s.mipLevelOffset[level - 1]);
        int xs = sw > 1 ? 2 : 1, ys = sh > 1 ? 2 : 1; // a one-texel-wide (or -high) level averages pairs only
        for (int y = 0; y < dh; y++) {
            const uint8_t *r0 = src + (size_t)(y * ys) * spitch, *r1 = r0 + (size_t)(ys - 1) * spitch;
            uint8_t *o = dst + (size_t)y * dpitch;
            for (int x = 0; x < dw; x++) {
                const uint8_t *a = r0 + (size_t)(x * xs) * (size_t)bpp, *b = a + (size_t)(xs - 1) * (size_t)bpp;
                const uint8_t *c = r1 + (size_t)(x * xs) * (size_t)bpp, *d = c + (size_t)(xs - 1) * (size_t)bpp;
                for (int k = 0; k < bpp; k++) o[x * bpp + k] = (uint8_t)((a[k] + b[k] + c[k] + d[k] + 2) / 4);
            }
        }
        src = dst; spitch = dpitch; sw = dw; sh = dh;
    }
    invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, s.mipmaps, s.mipmapSize);
}

static int texelBytes(GLenum format) {
    switch (format) {
    case GL_RGBA: return 4;
    case GL_RGB: return 3;
    case GL_RG: return 2;
    default: return 1; // GL_RED, GL_ALPHA, GL_LUMINANCE
    }
}

static void copyTexels(Texture &t, int x, int y, int w, int h, GLenum format, const void *pixels) {
    if (inFlight(t.drawnTag)) gpuIdle(); // written in place: no queued draw may still sample it
    int bpp = texelBytes(format);
    int dstBpp = t.tex.surface.format == GX2_SURFACE_FORMAT_UNORM_R8 ? 1 : 4;
    size_t srcRow = ((size_t)w * (size_t)bpp + (size_t)S.unpackAlign - 1) / (size_t)S.unpackAlign * (size_t)S.unpackAlign;
    uint8_t *dst = (uint8_t *)t.tex.surface.image;
    size_t pitch = (size_t)t.tex.surface.pitch * (size_t)dstBpp;
    for (int row = 0; row < h; row++) {
        const uint8_t *in = (const uint8_t *)pixels + (size_t)row * srcRow;
        uint8_t *out = dst + (size_t)(y + row) * pitch + (size_t)x * (size_t)dstBpp;
        if (bpp == dstBpp) {
            memcpy(out, in, (size_t)w * (size_t)bpp);
        } else if (dstBpp == 4) { // RGB or RG expanded to RGBA
            for (int i = 0; i < w; i++) {
                out[i * 4 + 0] = in[i * bpp];
                out[i * 4 + 1] = bpp > 1 ? in[i * bpp + 1] : 0;
                out[i * 4 + 2] = bpp > 2 ? in[i * bpp + 2] : 0;
                out[i * 4 + 3] = 255;
            }
        }
    }
    invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, t.tex.surface.image, t.tex.surface.imageSize);
}

GL_APICALL void GL_APIENTRY glTexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint, GLenum format,
                                         GLenum type, const void *pixels) {
    Texture *t = target == GL_TEXTURE_2D ? S.textures.get(S.unitTex[S.activeUnit]) : nullptr;
    if (!t || level != 0) return;
    bool depth = format == GL_DEPTH_COMPONENT || format == GL_DEPTH_STENCIL;
    if (!depth && type != GL_UNSIGNED_BYTE) { WKLOG("unsupported texture type 0x%x\n", type); return; }
    GX2SurfaceFormat fmt;
    uint32_t use, compMap;
    GX2TileMode tile;
    if (depth) {
        fmt = GX2_SURFACE_FORMAT_FLOAT_R32;
        use = GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_DEPTH_BUFFER;
        compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_0, GX2_SQ_SEL_0, GX2_SQ_SEL_1);
        tile = GX2_TILE_MODE_DEFAULT;
    } else if (texelBytes(format) == 1) {
        fmt = GX2_SURFACE_FORMAT_UNORM_R8;
        use = GX2_SURFACE_USE_TEXTURE;
        // single-channel data: red for GL_RED, alpha for GL_ALPHA
        compMap = format == GL_ALPHA ? GX2_COMP_MAP(GX2_SQ_SEL_0, GX2_SQ_SEL_0, GX2_SQ_SEL_0, GX2_SQ_SEL_R)
                                     : GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_0, GX2_SQ_SEL_0, GX2_SQ_SEL_1);
        tile = GX2_TILE_MODE_LINEAR_ALIGNED;
    } else {
        fmt = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
        // no initial data: most likely a render target
        use = pixels ? GX2_SURFACE_USE_TEXTURE : (GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_COLOR_BUFFER);
        compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_A);
        tile = pixels ? GX2_TILE_MODE_LINEAR_ALIGNED : GX2_TILE_MODE_DEFAULT;
    }
    (void)internal;
    GX2Surface &s = t->tex.surface;
    bool same = t->allocated && (int)s.width == w && (int)s.height == h && s.format == fmt && s.use == (GX2SurfaceUse)use &&
                s.tileMode == tile;
    if (!same) {
        retire(s.image); // mip levels, if any, live in the same block
        memset(&t->tex, 0, sizeof t->tex);
        initSurface(s, w, h, fmt, use, tile);
        s.image = gpuAlloc(s.imageSize, s.alignment);
        if (!s.image) { t->allocated = false; return; }
        memset(s.image, 0, s.imageSize);
        t->tex.viewNumMips = 1;
        t->tex.viewNumSlices = 1;
        t->tex.compMap = compMap;
        GX2InitTextureRegs(&t->tex);
        t->allocated = true;
        t->isDepth = depth;
        t->cpuWritable = tile == GX2_TILE_MODE_LINEAR_ALIGNED;
        for (Framebuffer *f : S.framebuffers.items) if (f) f->dirty = true;
    }
    if (pixels && t->cpuWritable) copyTexels(*t, 0, 0, w, h, format, pixels);
    else invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, s.image, s.imageSize);
}
GL_APICALL void GL_APIENTRY glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format,
                                            GLenum type, const void *pixels) {
    Texture *t = target == GL_TEXTURE_2D ? S.textures.get(S.unitTex[S.activeUnit]) : nullptr;
    if (!t || !t->allocated || level != 0 || type != GL_UNSIGNED_BYTE || !pixels) return;
    if (!t->cpuWritable) { WKLOG("glTexSubImage2D on a render-target texture is not supported\n"); return; }
    if (x < 0 || y < 0 || x + w > (int)t->tex.surface.width || y + h > (int)t->tex.surface.height) return;
    copyTexels(*t, x, y, w, h, format, pixels);
}

// ---- GL: framebuffer objects ----------------------------------------------------

GL_APICALL void GL_APIENTRY glGenFramebuffers(GLsizei n, GLuint *out) { for (GLsizei i = 0; i < n; i++) out[i] = S.framebuffers.add(); }
GL_APICALL void GL_APIENTRY glDeleteFramebuffers(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) {
        if (ids[i] && ids[i] == S.fbo) { S.fbo = 0; if (S.ready) bindTargets(); }
        S.framebuffers.remove(ids[i]);
    }
}
GL_APICALL void GL_APIENTRY glBindFramebuffer(GLenum, GLuint id) {
    if (S.fbo == id) return;
    S.fbo = id;
    if (S.ready) bindTargets();
}
GL_APICALL void GL_APIENTRY glFramebufferTexture2D(GLenum, GLenum attachment, GLenum, GLuint tex, GLint) {
    Framebuffer *f = S.framebuffers.get(S.fbo);
    if (!f) return;
    if (attachment == GL_COLOR_ATTACHMENT0) f->colorTex = tex;
    else if (attachment == GL_DEPTH_ATTACHMENT || attachment == GL_DEPTH_STENCIL_ATTACHMENT) f->depthTex = tex;
    else return;
    f->dirty = true;
    if (S.ready) bindTargets();
}
GL_APICALL GLenum GL_APIENTRY glCheckFramebufferStatus(GLenum) {
    Framebuffer *f = S.framebuffers.get(S.fbo);
    if (!f) return GL_FRAMEBUFFER_COMPLETE;
    Texture *c = S.textures.get(f->colorTex), *d = S.textures.get(f->depthTex);
    return (c && c->allocated) || (d && d->allocated) ? GL_FRAMEBUFFER_COMPLETE : GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
}

// ---- GL: queries (GL_EXT_disjoint_timer_query's TIME_ELAPSED only) ---------------
// Two bottom-of-pipe GPU timestamps around the measured work. Cemu never writes real
// timestamps (on purpose), so there every result reads as disjoint and games drop it.

GL_APICALL void GL_APIENTRY glGenQueries(GLsizei n, GLuint *out) {
    for (GLsizei i = 0; i < n; i++) {
        out[i] = S.queries.add();
        Query *q = S.queries.get(out[i]);
        q->ts = (uint64_t *)gpuAlloc(64, 64);
        if (q->ts) { q->ts[0] = q->ts[1] = WKGL_NO_TIMESTAMP; DCFlushRange(q->ts, 64); }
    }
}
GL_APICALL void GL_APIENTRY glDeleteQueries(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) {
        Query *q = S.queries.get(ids[i]);
        if (q) retire(q->ts);
        S.queries.remove(ids[i]);
    }
}
GL_APICALL void GL_APIENTRY glBeginQuery(GLenum target, GLuint id) {
    Query *q = S.queries.get(id);
    if (target != WKGL_TIME_ELAPSED || !q || !q->ts || !S.ready || S.background) return;
    q->ts[0] = q->ts[1] = WKGL_NO_TIMESTAMP;
    DCFlushRange(q->ts, 64); // written back now, so no later eviction overwrites the GPU's values
    GX2SampleBottomGPUCycle(&q->ts[0]);
    S.activeQuery = id;
}
GL_APICALL void GL_APIENTRY glEndQuery(GLenum target) {
    Query *q = S.queries.get(S.activeQuery);
    S.activeQuery = 0;
    if (target != WKGL_TIME_ELAPSED || !q || !q->ts || !S.ready || S.background) return;
    GX2SampleBottomGPUCycle(&q->ts[1]);
}
static bool queryResult(GLuint id, uint64_t *ns) { // false while not written yet
    Query *q = S.queries.get(id);
    if (!q || !q->ts) { *ns = 0; return true; }
    DCInvalidateRange(q->ts, 64);
    uint64_t a = q->ts[0], b = q->ts[1];
    if (a == WKGL_NO_TIMESTAMP || b == WKGL_NO_TIMESTAMP) return false;
    if (a == WKGL_BAD_TIMESTAMP || b == WKGL_BAD_TIMESTAMP) { S.disjoint = true; *ns = 0; return true; } // Cemu
    *ns = gpuTicksToNs(a, b);
    return true;
}
GL_APICALL void GL_APIENTRY glGetQueryObjectuiv(GLuint id, GLenum pname, GLuint *out) {
    uint64_t ns = 0;
    bool ready = queryResult(id, &ns);
    *out = pname == GL_QUERY_RESULT_AVAILABLE ? (GLuint)ready : (GLuint)ns;
}
GL_APICALL void GL_APIENTRY glGetQueryObjectui64vEXT(GLuint id, GLenum pname, GLuint64 *out) {
    uint64_t ns = 0;
    bool ready = queryResult(id, &ns);
    *out = pname == GL_QUERY_RESULT_AVAILABLE ? (GLuint64)ready : (GLuint64)ns;
}

// ---- GL: buffers and vertex arrays ------------------------------------------

GL_APICALL void GL_APIENTRY glGenBuffers(GLsizei n, GLuint *out) { for (GLsizei i = 0; i < n; i++) out[i] = S.buffers.add(); }
GL_APICALL void GL_APIENTRY glDeleteBuffers(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) {
        Buffer *b = S.buffers.get(ids[i]);
        if (!b) continue;
        retire(b->data);
        S.buffers.remove(ids[i]);
    }
}
GL_APICALL void GL_APIENTRY glBindBuffer(GLenum target, GLuint id) {
    if (target == GL_ARRAY_BUFFER) S.arrayBuffer = id;
    else if (target == GL_ELEMENT_ARRAY_BUFFER) curVao()->elementBuffer = id;
}
static Buffer *boundBuffer(GLenum target) {
    return S.buffers.get(target == GL_ELEMENT_ARRAY_BUFFER ? curVao()->elementBuffer : S.arrayBuffer);
}
GL_APICALL void GL_APIENTRY glBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum) {
    Buffer *b = boundBuffer(target);
    if (!b) { setError(GL_INVALID_OPERATION); return; }
    // Draws are queued, not run: storage a queued draw may still read is retired, never reused.
    if (inFlight(b->drawnTag) || (size_t)size > b->size || !b->data) {
        retire(b->data);
        b->data = size ? gpuAlloc((size_t)size, 0x100) : nullptr;
        b->drawnTag = 0;
    }
    b->size = (size_t)size;
    if (b->data && data) memcpy(b->data, data, (size_t)size);
    if (b->data) invalidate(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, b->data, (uint32_t)size);
}
GL_APICALL void GL_APIENTRY glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data) {
    Buffer *b = boundBuffer(target);
    if (!b || !b->data || (size_t)(offset + size) > b->size) { setError(GL_INVALID_VALUE); return; }
    // A buffer the GPU may still be reading is replaced, not written: the copy
    // is the price of a partial write into one. Only the bytes that changed in
    // memory are flushed, which keeps many small writes a frame cheap.
    bool moved = false;
    if (inFlight(b->drawnTag)) {
        void *fresh = gpuAlloc(b->size, 0x100);
        if (!fresh) return;
        size_t end = (size_t)(offset + size);
        if (offset > 0) memcpy(fresh, b->data, (size_t)offset);
        if (end < b->size) memcpy((uint8_t *)fresh + end, (uint8_t *)b->data + end, b->size - end);
        retire(b->data);
        b->data = fresh;
        b->drawnTag = 0;
        moved = true;
    }
    memcpy((uint8_t *)b->data + offset, data, (size_t)size);
    if (moved) invalidate(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, b->data, (uint32_t)b->size);
    else invalidate(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, (uint8_t *)b->data + offset, (uint32_t)size);
}

GL_APICALL void GL_APIENTRY glGenVertexArrays(GLsizei n, GLuint *out) { for (GLsizei i = 0; i < n; i++) out[i] = S.vaos.add(); }
GL_APICALL void GL_APIENTRY glDeleteVertexArrays(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) S.vaos.remove(ids[i]);
}
GL_APICALL void GL_APIENTRY glBindVertexArray(GLuint id) { S.vao = id; }
GL_APICALL void GL_APIENTRY glEnableVertexAttribArray(GLuint i) {
    if (i < MAX_ATTRIBS) { curVao()->attribs[i].enabled = true; curVao()->serial++; }
}
GL_APICALL void GL_APIENTRY glDisableVertexAttribArray(GLuint i) {
    if (i < MAX_ATTRIBS) { curVao()->attribs[i].enabled = false; curVao()->serial++; }
}
GL_APICALL void GL_APIENTRY glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean normalized, GLsizei stride,
                                                  const void *pointer) {
    if (i >= MAX_ATTRIBS) return;
    Attrib &a = curVao()->attribs[i];
    a.size = size; a.type = type; a.normalized = normalized; a.stride = stride;
    a.offset = (size_t)pointer; a.buffer = S.arrayBuffer;
    curVao()->serial++;
}
GL_APICALL void GL_APIENTRY glVertexAttribDivisor(GLuint i, GLuint divisor) {
    if (i < MAX_ATTRIBS) { curVao()->attribs[i].divisor = divisor; curVao()->serial++; }
}

// ---- GL: shaders and programs -----------------------------------------------

GL_APICALL GLuint GL_APIENTRY glCreateShader(GLenum type) {
    GLuint id = S.shaders.add();
    S.shaders.get(id)->type = type;
    return id;
}
GL_APICALL void GL_APIENTRY glShaderSource(GLuint id, GLsizei count, const GLchar *const *strings, const GLint *lengths) {
    Shader *s = S.shaders.get(id);
    if (!s) return;
    s->source.clear();
    for (GLsizei i = 0; i < count; i++) {
        if (lengths && lengths[i] >= 0) s->source.append(strings[i], (size_t)lengths[i]);
        else s->source.append(strings[i]);
    }
}
// Compilation happens at link time, when both stages are known.
GL_APICALL void GL_APIENTRY glCompileShader(GLuint) {}
GL_APICALL void GL_APIENTRY glGetShaderiv(GLuint, GLenum pname, GLint *out) {
    *out = pname == GL_COMPILE_STATUS ? GL_TRUE : 0;
}
GL_APICALL void GL_APIENTRY glGetShaderInfoLog(GLuint, GLsizei max, GLsizei *len, GLchar *log) {
    if (max > 0) log[0] = 0;
    if (len) *len = 0;
}
GL_APICALL void GL_APIENTRY glDeleteShader(GLuint) {} // sources stay: programs may link later

GL_APICALL GLuint GL_APIENTRY glCreateProgram(void) { return S.programs.add(); }
GL_APICALL void GL_APIENTRY glAttachShader(GLuint pid, GLuint sid) {
    Program *p = S.programs.get(pid);
    Shader *s = S.shaders.get(sid);
    if (!p || !s) return;
    (s->type == GL_VERTEX_SHADER ? p->vs : p->fs) = sid;
}
GL_APICALL void GL_APIENTRY glLinkProgram(GLuint pid) {
    Program *p = S.programs.get(pid);
    if (!p) return;
    Shader *vs = S.shaders.get(p->vs), *fs = S.shaders.get(p->fs);
    p->linked = false;
    if (!vs || !fs) { p->log = "program needs a vertex and a fragment shader"; return; }
    p->log.clear();
    if (!loadProgramShaders(*p, vs->source, fs->source)) return;
    reflect(*p);
    p->fetch = FetchBinding();
    p->linked = true;
}
GL_APICALL void GL_APIENTRY glGetProgramiv(GLuint pid, GLenum pname, GLint *out) {
    Program *p = S.programs.get(pid);
    if (pname == GL_LINK_STATUS) *out = p && p->linked;
    else if (pname == GL_INFO_LOG_LENGTH) *out = p ? (GLint)p->log.size() + 1 : 0;
    else *out = 0;
}
GL_APICALL void GL_APIENTRY glGetProgramInfoLog(GLuint pid, GLsizei max, GLsizei *len, GLchar *log) {
    Program *p = S.programs.get(pid);
    int n = 0;
    if (p && max > 0) { n = snprintf(log, (size_t)max, "%s", p->log.c_str()); if (n >= max) n = max - 1; }
    if (len) *len = n;
}
GL_APICALL void GL_APIENTRY glUseProgram(GLuint pid) { S.program = pid; }
GL_APICALL void GL_APIENTRY glDeleteProgram(GLuint) {}

GL_APICALL GLint GL_APIENTRY glGetUniformLocation(GLuint pid, const GLchar *name) {
    Program *p = S.programs.get(pid);
    if (!p) return -1;
    std::string n = baseName(name);
    for (size_t i = 0; i < p->uniforms.size(); i++)
        if (p->uniforms[i].name == n) return (GLint)i;
    return -1;
}
GL_APICALL GLint GL_APIENTRY glGetAttribLocation(GLuint pid, const GLchar *name) {
    Program *p = S.programs.get(pid);
    if (!p || !p->gvs) return -1;
    for (uint32_t i = 0; i < p->gvs->attribVarCount; i++)
        if (!strcmp(p->gvs->attribVars[i].name, name)) return (GLint)p->gvs->attribVars[i].location;
    return -1;
}

GL_APICALL void GL_APIENTRY glUniform1i(GLint loc, GLint v) { setUniform(loc, 1, 1, &v, true); }
GL_APICALL void GL_APIENTRY glUniform1f(GLint loc, GLfloat x) { setUniform(loc, 1, 1, &x, false); }
GL_APICALL void GL_APIENTRY glUniform2f(GLint loc, GLfloat x, GLfloat y) { GLfloat v[2] = {x, y}; setUniform(loc, 2, 1, v, false); }
GL_APICALL void GL_APIENTRY glUniform3f(GLint loc, GLfloat x, GLfloat y, GLfloat z) { GLfloat v[3] = {x, y, z}; setUniform(loc, 3, 1, v, false); }
GL_APICALL void GL_APIENTRY glUniform4f(GLint loc, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { GLfloat v[4] = {x, y, z, w}; setUniform(loc, 4, 1, v, false); }
GL_APICALL void GL_APIENTRY glUniform1fv(GLint loc, GLsizei n, const GLfloat *v) { setUniform(loc, 1, n, v, false); }
GL_APICALL void GL_APIENTRY glUniform2fv(GLint loc, GLsizei n, const GLfloat *v) { setUniform(loc, 2, n, v, false); }
GL_APICALL void GL_APIENTRY glUniform3fv(GLint loc, GLsizei n, const GLfloat *v) { setUniform(loc, 3, n, v, false); }
GL_APICALL void GL_APIENTRY glUniform4fv(GLint loc, GLsizei n, const GLfloat *v) { setUniform(loc, 4, n, v, false); }
GL_APICALL void GL_APIENTRY glUniformMatrix4fv(GLint loc, GLsizei n, GLboolean, const GLfloat *v) {
    setUniform(loc, 4, n * 4, v, false); // four column registers per matrix
}

// ---- GL: draws ----------------------------------------------------------------

GL_APICALL void GL_APIENTRY glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei instances) {
    if (count <= 0 || instances <= 0 || !prepareDraw()) return;
    S.st.draws++; S.st.verts += (uint64_t)count * (uint64_t)instances;
    GX2DrawEx(primitive(mode), (uint32_t)count, (uint32_t)first, (uint32_t)instances);
}
GL_APICALL void GL_APIENTRY glDrawArrays(GLenum mode, GLint first, GLsizei count) { glDrawArraysInstanced(mode, first, count, 1); }
GL_APICALL void GL_APIENTRY glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances) {
    if (count <= 0 || instances <= 0 || !prepareDraw()) return;
    Buffer *b = S.buffers.get(curVao()->elementBuffer);
    if (!b || !b->data) return;
    if (type != GL_UNSIGNED_INT && type != GL_UNSIGNED_SHORT) { WKLOG("unsupported index type 0x%x\n", type); return; }
    b->drawnTag = curTag();
    S.st.draws++; S.st.verts += (uint64_t)count * (uint64_t)instances;
    GX2DrawIndexedEx(primitive(mode), (uint32_t)count, type == GL_UNSIGNED_INT ? GX2_INDEX_TYPE_U32 : GX2_INDEX_TYPE_U16,
                     (uint8_t *)b->data + (size_t)indices, 0, (uint32_t)instances);
}
GL_APICALL void GL_APIENTRY glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) {
    glDrawElementsInstanced(mode, count, type, indices, 1);
}

} // extern "C"
