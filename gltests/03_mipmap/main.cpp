// wkgl test 3: minification with mipmap min filters on a texture that has one level,
// and with real mip levels from glGenerateMipmap.
// A 220x220 checkerboard (10 px cells, red/white) is drawn four times on a dark background;
// each quad is magnified (230 px) or minified (150 px, 48 px) and must show the checkerboard:
//   row 1  GL_LINEAR                 at 230, 150 and 48 px  (48 px: a pinkish mush is fine)
//   row 2  GL_LINEAR_MIPMAP_LINEAR   at 230, 150 and 48 px, one level only
//   row 3  GL_LINEAR_MIPMAP_LINEAR   after glGenerateMipmap: the 48 px quad is an even pink
// A flat single colour at 150 px in row 2 is the bug reported on 2026-12-12.
#include <SDL2/SDL.h>
#include <GLES3/gl3.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

static const char *VS_RECT = R"(#version 300 es
precision highp float;
layout(location=0) in vec2 aPos;
uniform vec4 uRect;
out vec2 vUV;
void main(){ vUV = aPos; gl_Position = vec4(mix(uRect.xy, uRect.zw, aPos), 0.0, 1.0); }
)";
static const char *FS_TEX = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform sampler2D uTex;
out vec4 fragColor;
void main(){ fragColor = texture(uTex, vUV); }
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

static GLuint checker(int size, GLenum minFilter, bool mips) {
    std::vector<unsigned char> px((size_t)size * size * 4);
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            bool red = ((x / 10) + (y / 10)) & 1;
            unsigned char *p = &px[((size_t)y * size + x) * 4];
            p[0] = 255; p[1] = red ? 0 : 255; p[2] = red ? 0 : 255; p[3] = 255;
        }
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (mips) glGenerateMipmap(GL_TEXTURE_2D);
    return t;
}

// a quad of `px` pixels with its top-left corner at (x, y) in pixels
static void quad(GLuint prog, int w, int h, int x, int y, int px) {
    float x0 = 2.0f * x / w - 1, x1 = 2.0f * (x + px) / w - 1;
    float y1 = 1 - 2.0f * y / h, y0 = 1 - 2.0f * (y + px) / h;
    glUniform4f(glGetUniformLocation(prog, "uRect"), x0, y0, x1, y1);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

int main(int, char **) {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_Window *win = SDL_CreateWindow("wkgl mipmaps", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720, SDL_WINDOW_OPENGL);
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!win || !ctx) { SDL_Log("no GL context: %s", SDL_GetError()); return 1; }
    SDL_GL_SetSwapInterval(1);

    GLuint pTex = program(VS_RECT, FS_TEX);
    const float verts[] = {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1};
    GLuint vao, vbo;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);

    GLuint rows[3] = {checker(220, GL_LINEAR, false), checker(220, GL_LINEAR_MIPMAP_LINEAR, false),
                      checker(220, GL_LINEAR_MIPMAP_LINEAR, true)};
    const int sizes[3] = {230, 150, 48};

    const char *fenv = getenv("WK_FRAMES");
    int frames = fenv ? atoi(fenv) : -1;
    bool running = true;
    for (int frame = 0; running && frames != 0; frame++) {
        if (frames > 0) frames--;
        SDL_Event e;
        while (SDL_PollEvent(&e))
            if (e.type == SDL_QUIT || (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE)) running = false;

        int w, h;
        SDL_GL_GetDrawableSize(win, &w, &h);
        glViewport(0, 0, w, h);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glClearColor(0.05f, 0.1f, 0.2f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(pTex);
        glUniform1i(glGetUniformLocation(pTex, "uTex"), 0);
        glActiveTexture(GL_TEXTURE0);
        for (int r = 0; r < 3; r++) {
            glBindTexture(GL_TEXTURE_2D, rows[r]);
            int x = 40;
            for (int c = 0; c < 3; c++) {
                quad(pTex, w, h, x, 20 + r * 235, sizes[c]);
                x += sizes[c] + 40;
            }
        }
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
