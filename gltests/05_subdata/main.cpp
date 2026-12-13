// wkgl test 5: small glBufferSubData writes into one dynamic vertex buffer that is
// drawn in the same frame, the way a game appends skid marks or particles.
// 16x8 quads start dark grey. Every frame the buffer is drawn (top half), then four
// quads get their final colour with one small write each, then it is drawn again
// (bottom half). The first write of a frame lands on a buffer the GPU still reads,
// the other three on the fresh copy. After 32 frames both halves must show the same
// full gradient: red grows to the right, green grows downwards, no grey quad left.
#include <SDL2/SDL.h>
#include <GLES3/gl3.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

static const char *VS_Q = R"(#version 300 es
precision highp float;
layout(location=0) in vec2 aPos;
layout(location=1) in vec4 aCol;
uniform vec2 uOff;
out vec4 vCol;
void main(){ vCol = aCol; gl_Position = vec4(aPos + uOff, 0.0, 1.0); }
)";
static const char *FS_Q = R"(#version 300 es
precision highp float;
in vec4 vCol;
out vec4 fragColor;
void main(){ fragColor = vCol; }
)";

struct Vert { float x, y; unsigned char r, g, b, a; };
enum { COLS = 16, ROWS = 8, QUADS = COLS * ROWS };

static void quadVerts(Vert *v, int q, bool final) {
    int c = q % COLS, r = q / COLS;
    float x0 = -0.9f + 1.8f * c / COLS, x1 = x0 + 1.8f / COLS * 0.9f;
    float y1 = 0.9f - 0.8f * r / ROWS, y0 = y1 - 0.8f / ROWS * 0.9f;
    unsigned char R = final ? (unsigned char)(c * 16 + 15) : 40, G = final ? (unsigned char)(r * 32 + 31) : 40,
                  B = final ? 128 : 40;
    const float xy[6][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y0}, {x1, y1}, {x0, y1}};
    for (int i = 0; i < 6; i++) v[i] = {xy[i][0], xy[i][1], R, G, B, 255};
}

int main(int, char **) {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_Window *win = SDL_CreateWindow("wkgl subdata", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720, SDL_WINDOW_OPENGL);
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!win || !ctx) { SDL_Log("no GL context: %s", SDL_GetError()); return 1; }
    SDL_GL_SetSwapInterval(1);

    GLuint prog = glCreateProgram();
    const char *src[2] = {VS_Q, FS_Q};
    GLenum type[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    for (int i = 0; i < 2; i++) {
        GLuint s = glCreateShader(type[i]);
        glShaderSource(s, 1, &src[i], nullptr);
        glCompileShader(s);
        glAttachShader(prog, s);
    }
    glLinkProgram(prog);
    GLint uOff = glGetUniformLocation(prog, "uOff");

    std::vector<Vert> all(QUADS * 6);
    for (int q = 0; q < QUADS; q++) quadVerts(&all[q * 6], q, false);
    GLuint vao, vbo;
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, all.size() * sizeof(Vert), all.data(), GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vert), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vert), (void *)8);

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
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glUseProgram(prog);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);

        glUniform2f(uOff, 0.0f, 0.0f);
        glDrawArrays(GL_TRIANGLES, 0, QUADS * 6);
        for (int k = 0; k < 4; k++) {
            int q = (frame * 4 + k) % QUADS;
            Vert v[6];
            quadVerts(v, q, true);
            glBufferSubData(GL_ARRAY_BUFFER, q * sizeof v, sizeof v, v);
        }
        glUniform2f(uOff, 0.0f, -0.95f);
        glDrawArrays(GL_TRIANGLES, 0, QUADS * 6);

#ifndef __WIIU__
        const char *dump = getenv("WK_DUMP");
        if (dump && frame == 40) {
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
