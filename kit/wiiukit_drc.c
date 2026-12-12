/* The GamePad's screen as a second display, and its touchscreen.
 *
 * SDL shows the same picture on the TV and on the GamePad: its renderer copies one
 * colour buffer to both scan buffers before every swap. The link wraps that copy
 * (-Wl,--wrap=GX2CopyColorBufferToScanBuffer, set by wiiukit.cmake), and when a game
 * has handed over a picture of its own, the GamePad gets that one instead:
 *
 *   uint32_t *px; int pitch;
 *   if (wk_drc_begin(854, 480, &px, &pitch) == 0) {   // any size: the copy scales
 *       px[y * pitch + x] = WK_DRC_RGBA(r, g, b);     // write the picture (CPU memory)
 *       wk_drc_end();                                  // shown from the next present on
 *   }
 *   wk_drc_mirror();                                   // back to the TV picture
 *
 * Two buffers alternate, so the picture being written is never the one being shown.
 * The touchscreen comes through SDL's finger events: wk_touch_pressed gives each new
 * touch once, wk_touch_held the finger's position while it stays down (0..1 of the
 * screen). On the desktop there is no second screen: wk_drc_begin fails and games
 * draw nothing. The remote's `finger X Y` command sends a touch for testing. */
#include "wiiukit.h"
#include <SDL2/SDL.h>
#include <string.h>

#ifdef __WIIU__
#include <gx2/surface.h>
#include <gx2/swap.h>
#include <gx2/mem.h>
#include <gx2/enum.h>
#include <coreinit/memdefaultheap.h>

static GX2ColorBuffer bufs[2];
static int front = -1, back, custom, bw, bh;

static int alloc(int w, int h) {
    for (int i = 0; i < 2; i++) {
        GX2ColorBuffer *cb = &bufs[i];
        if (cb->surface.image) MEMFreeToDefaultHeap(cb->surface.image);
        memset(cb, 0, sizeof *cb);
        cb->surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
        cb->surface.width = (uint32_t)w; cb->surface.height = (uint32_t)h;
        cb->surface.depth = 1; cb->surface.mipLevels = 1;
        cb->surface.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
        cb->surface.aa = GX2_AA_MODE1X;
        cb->surface.use = GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_COLOR_BUFFER;
        cb->surface.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;   /* the CPU writes it */
        cb->viewNumSlices = 1;
        GX2CalcSurfaceSizeAndAlignment(&cb->surface);
        cb->surface.image = MEMAllocFromDefaultHeapEx(cb->surface.imageSize, (int32_t)cb->surface.alignment);
        if (!cb->surface.image) { wk_log("wiiukit: no memory for the GamePad picture (%u bytes)", cb->surface.imageSize); return -1; }
        memset(cb->surface.image, 0, cb->surface.imageSize);
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU, cb->surface.image, cb->surface.imageSize);
        GX2InitColorBufferRegs(cb);
    }
    bw = w; bh = h; front = -1; back = 0;
    wk_log("wiiukit: GamePad picture %dx%d, pitch %u", w, h, bufs[0].surface.pitch);
    return 0;
}

int wk_drc_begin(int w, int h, uint32_t **pixels, int *pitch) {
    if (w < 1 || h < 1) return -1;
    if ((w != bw || h != bh) && alloc(w, h)) return -1;
    *pixels = (uint32_t *)bufs[back].surface.image;
    *pitch = (int)bufs[back].surface.pitch;
    return 0;
}

void wk_drc_end(void) {
    GX2ColorBuffer *cb = &bufs[back];
    if (!cb->surface.image) return;
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU | GX2_INVALIDATE_MODE_TEXTURE | GX2_INVALIDATE_MODE_COLOR_BUFFER,
                  cb->surface.image, cb->surface.imageSize);
    front = back; back ^= 1; custom = 1;
}

void wk_drc_mirror(void) { custom = 0; }
int wk_drc_showing_own(void) { return custom && front >= 0; }

void __real_GX2CopyColorBufferToScanBuffer(const GX2ColorBuffer *buffer, GX2ScanTarget target);
void __wrap_GX2CopyColorBufferToScanBuffer(const GX2ColorBuffer *buffer, GX2ScanTarget target) {
    /* remote set drctv 1: the GamePad picture on the TV too (to see it where only the TV
     * can be captured, as in Cemu) */
    int tv_too = wk_remote_knob("drctv");
    if (((target & (GX2_SCAN_TARGET_DRC0 | GX2_SCAN_TARGET_DRC1)) || tv_too) && custom && front >= 0) {
        static int said;
        if ((said++ % 600) == 0)
            wk_log("wiiukit: the GamePad shows the game's own picture (target %d, buffer %p %ux%u pitch %u, sdl's %p %ux%u)", (int)target,
                   bufs[front].surface.image, bufs[front].surface.width, bufs[front].surface.height, bufs[front].surface.pitch,
                   buffer->surface.image, buffer->surface.width, buffer->surface.height);
        __real_GX2CopyColorBufferToScanBuffer(&bufs[front], target);
    }
    else
        __real_GX2CopyColorBufferToScanBuffer(buffer, target);
}
#else
int wk_drc_begin(int w, int h, uint32_t **pixels, int *pitch) { (void)w; (void)h; (void)pixels; (void)pitch; return -1; }
void wk_drc_end(void) {}
void wk_drc_mirror(void) {}
int wk_drc_showing_own(void) { return 0; }
#endif

/* ---- touch ---- */
static volatile float tx, ty;
static volatile int held, pressed;

static int SDLCALL touch_watch(void *ud, SDL_Event *e) {
    (void)ud;
    switch (e->type) {
    case SDL_FINGERDOWN: tx = e->tfinger.x; ty = e->tfinger.y; held = 1; pressed = 1; break;
    case SDL_FINGERMOTION: tx = e->tfinger.x; ty = e->tfinger.y; break;
    case SDL_FINGERUP: tx = e->tfinger.x; ty = e->tfinger.y; held = 0; break;
    default: break;
    }
    return 0;
}

void wk_drc_init(void) {
    static int added;
    if (!added) { SDL_AddEventWatch(touch_watch, NULL); added = 1; }
}

int wk_touch_pressed(float *x, float *y) {
    if (!pressed) return 0;
    pressed = 0;
    if (x) *x = tx;
    if (y) *y = ty;
    return 1;
}

int wk_touch_held(float *x, float *y) {
    if (!held) return 0;
    if (x) *x = tx;
    if (y) *y = ty;
    return 1;
}
