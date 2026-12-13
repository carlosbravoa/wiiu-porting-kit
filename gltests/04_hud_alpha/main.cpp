// wkgl test 4: HUD-style alpha textures, one level, not a power of two, drawn minified with
// alpha blending and the depth test on, after a depth-written background, and re-uploaded
// every frame (a moving marker). The shape of the texture's alpha must come through.
// Expected picture, left to right, top row:
//   A  220x220 "minimap" (white ring, alpha outside = 0) at 150 px, blended, depth test on
//   B  the same texture at 230 px, blend off, at the end of the frame (plain copy)
//   C  the same texture at 150 px, blend on, depth test off
//   D  32x32 "star" (white cross, alpha 0 around it) at 20 px, blended, over the background
// Bottom row: the background alone (a grey quad written with depth) for reference.
// Failure modes reported from a game (2026-12-12): A as a flat faint rectangle while B is
// right; speckle in the transparent area around D.
#include <SDL2/SDL.h>
#include <GLES3/gl3.h>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>

static const char *VS_RECT = R"(#version 300 es
precision highp float;
layout(location=0) in vec2 aPos;
uniform vec4 uRect;
uniform float uZ;
out vec2 vUV;
void main(){ vUV = aPos; gl_Position = vec4(mix(uRect.xy, uRect.zw, aPos), uZ, 1.0); }
)";
static const char *FS_TEX = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform sampler2D uTex;
uniform vec4 uTint;
out vec4 fragColor;
void main(){ fragColor = texture(uTex, vUV) * uTint; }
)";
static const char *FS_COL = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform vec4 uColor;
out vec4 fragColor;
void main(){ fragColor = uColor; }
)";

static GLuint program(const char *vs, const char *fs) {
    GLuint p = glCreateProgram();
    const char *src[2] = {vs, fs};
    GLenum type[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    for (int i = 0; i < 2; i++) {
        GLuint s = glCreateShader(type[i]);
        glShaderSource(s, 1, &src[i], nullptr);
        glCompileShader(s);
        glAttachShader(p, s);
    }
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(p, sizeof log, nullptr, log); SDL_Log("link: %s", log); }
    return p;
}

static void ringImage(std::vector<unsigned char> &px, int size, int frame) {
    px.assign((size_t)size * size * 4, 0);
    float c = size / 2.0f, r0 = size * 0.30f, r1 = size * 0.36f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float d = std::sqrt((x - c) * (x - c) + (y - c) * (y - c));
            unsigned char *p = &px[((size_t)y * size + x) * 4];
            if (d >= r0 && d <= r1) { p[0] = p[1] = p[2] = 255; p[3] = 255; }
        }
    // a moving marker on the ring: the texture changes every frame, like a minimap
    float a = frame * 0.05f;
    int mx = (int)(c + std::cos(a) * size * 0.33f), my = (int)(c + std::sin(a) * size * 0.33f);
    for (int y = my - 6; y <= my + 6; y++)
        for (int x = mx - 6; x <= mx + 6; x++)
            if (x >= 0 && y >= 0 && x < size && y < size) {
                unsigned char *p = &px[((size_t)y * size + x) * 4];
                p[0] = 255; p[1] = 200; p[2] = 0; p[3] = 255;
            }
}

static void starImage(std::vector<unsigned char> &px, int size) {
    px.assign((size_t)size * size * 4, 0);
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            bool on = (x >= size / 2 - 3 && x < size / 2 + 3) || (y >= size / 2 - 3 && y < size / 2 + 3);
            unsigned char *p = &px[((size_t)y * size + x) * 4];
            if (on) { p[0] = 255; p[1] = 230; p[2] = 40; p[3] = 255; }
        }
}

static GLuint makeTex(int size) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    (void)size;
    return t;
}

// a quad of `px` pixels with its top-left corner at (x, y) in pixels, at depth z
static void quad(GLuint prog, int w, int h, int x, int y, int px, float z) {
    float x0 = 2.0f * x / w - 1, x1 = 2.0f * (x + px) / w - 1;
    float y1 = 1 - 2.0f * y / h, y0 = 1 - 2.0f * (y + px) / h;
    glUniform4f(glGetUniformLocation(prog, "uRect"), x0, y0, x1, y1);
    glUniform1f(glGetUniformLocation(prog, "uZ"), z);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

int main(int, char **) {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window *win = SDL_CreateWindow("wkgl hud alpha", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720, SDL_WINDOW_OPENGL);
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!win || !ctx) { SDL_Log("no GL context: %s", SDL_GetError()); return 1; }
    SDL_GL_SetSwapInterval(1);

    GLuint pTex = program(VS_RECT, FS_TEX), pCol = program(VS_RECT, FS_COL);
    const float verts[] = {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1};
    GLuint vao, vbo;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);

    const int MAP = 220, STAR = 32;
    GLuint texMap = makeTex(MAP), texStar = makeTex(STAR);
    std::vector<unsigned char> px;
    starImage(px, STAR);
    glBindTexture(GL_TEXTURE_2D, texStar);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, STAR, STAR, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());

    const char *fenv = getenv("WK_FRAMES");
    int frames = fenv ? atoi(fenv) : -1;
    bool running = true;
    for (int frame = 0; running && frames != 0; frame++) {
        if (frames > 0) frames--;
        SDL_Event e;
        while (SDL_PollEvent(&e))
            if (e.type == SDL_QUIT || (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE)) running = false;

        // the minimap texture changes every frame
        ringImage(px, MAP, frame);
        glBindTexture(GL_TEXTURE_2D, texMap);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, MAP, MAP, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());

        int w, h;
        SDL_GL_GetDrawableSize(win, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.05f, 0.1f, 0.2f, 1.0f);
        glClearDepthf(1.0f);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        // "world": grey quads written with depth 0.5, under every HUD element and alone below
        glUseProgram(pCol);
        glUniform4f(glGetUniformLocation(pCol, "uColor"), 0.45f, 0.45f, 0.5f, 1.0f);
        quad(pCol, w, h, 20, 20, 760, 0.5f);
        quad(pCol, w, h, 20, 330, 230, 0.5f);

        // HUD: blended, depth test on, nearer than the world
        glUseProgram(pTex);
        glUniform1i(glGetUniformLocation(pTex, "uTex"), 0);
        glUniform4f(glGetUniformLocation(pTex, "uTint"), 1, 1, 1, 1);
        glActiveTexture(GL_TEXTURE0);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glBindTexture(GL_TEXTURE_2D, texMap);
        quad(pTex, w, h, 40, 40, 150, 0.0f);          // A
        glDisable(GL_DEPTH_TEST);
        quad(pTex, w, h, 520, 40, 150, 0.0f);         // C
        glBindTexture(GL_TEXTURE_2D, texStar);
        quad(pTex, w, h, 720, 40, 20, 0.0f);          // D
        quad(pTex, w, h, 720, 100, 32, 0.0f);         // D at 1:1
        // end of frame: plain copy, magnified
        glDisable(GL_BLEND);
        glBindTexture(GL_TEXTURE_2D, texMap);
        quad(pTex, w, h, 240, 40, 230, 0.0f);         // B

#ifndef __WIIU__
        const char *dump = getenv("WK_DUMP");
        if (dump && frame == 3) {
            std::vector<unsigned char> buf((size_t)w * h * 4);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf.data());
            FILE *f = fopen(dump, "wb");
            fprintf(f, "P6 %d %d 255\n", w, h);
            for (int y = h - 1; y >= 0; y--)
                for (int x = 0; x < w; x++) fwrite(&buf[((size_t)y * w + x) * 4], 1, 3, f);
            fclose(f);
        }
#endif
        SDL_GL_SwapWindow(win);
    }
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
