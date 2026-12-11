// wkgl test 1: plain OpenGL ES 3.0 + SDL2. A vertex-coloured triangle that
// slowly rotates over a teal background, with a small white instanced quad row.
// Exercises: shader link, mat4/float uniforms, float and normalized-byte
// attributes, VAOs, indexed + instanced draws, clear, viewport, swap.
#include <SDL2/SDL.h>
#include <GLES3/gl3.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>

static const char *VS = R"(#version 300 es
precision highp float;
layout(location=0) in vec2 aPos;
layout(location=1) in vec4 aCol;
layout(location=2) in vec2 iOffset;
uniform mat4 uMVP;
uniform float uScale;
out vec4 vCol;
void main(){ vCol = aCol; gl_Position = uMVP * vec4(aPos * uScale + iOffset, 0.0, 1.0); }
)";
static const char *FS = R"(#version 300 es
precision highp float;
in vec4 vCol;
uniform vec3 uTint;
out vec4 fragColor;
void main(){ fragColor = vec4(vCol.rgb * uTint, vCol.a); }
)";

static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    return s;
}

struct Vert { float x, y; unsigned char r, g, b, a; };

int main(int, char **) {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_Window *win = SDL_CreateWindow("wkgl triangle", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720, SDL_WINDOW_OPENGL);
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!win || !ctx) { SDL_Log("no GL context: %s", SDL_GetError()); return 1; }
    SDL_GL_SetSwapInterval(1);

    GLuint prog = glCreateProgram();
    glAttachShader(prog, compile(GL_VERTEX_SHADER, VS));
    glAttachShader(prog, compile(GL_FRAGMENT_SHADER, FS));
    glLinkProgram(prog);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(prog, sizeof log, nullptr, log); SDL_Log("link: %s", log); return 1; }
    GLint uMVP = glGetUniformLocation(prog, "uMVP"), uScale = glGetUniformLocation(prog, "uScale"),
          uTint = glGetUniformLocation(prog, "uTint");

    // triangle: red top, green bottom-left, blue bottom-right
    const Vert tri[] = {{0.0f, 0.6f, 255, 0, 0, 255}, {-0.6f, -0.5f, 0, 255, 0, 255}, {0.6f, -0.5f, 0, 0, 255, 255}};
    const float zero[2] = {0, 0};
    GLuint vao[2], vbo[4];
    glGenVertexArrays(2, vao);
    glGenBuffers(4, vbo);
    glBindVertexArray(vao[0]);
    glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof tri, tri, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vert), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vert), (void *)8);
    glBindBuffer(GL_ARRAY_BUFFER, vbo[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof zero, zero, GL_STATIC_DRAW);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
    glVertexAttribDivisor(2, 1);

    // five white quads along the bottom, one per instance, drawn with indices
    const Vert quad[] = {{-0.05f, -0.05f, 255, 255, 255, 255}, {0.05f, -0.05f, 255, 255, 255, 255},
                         {0.05f, 0.05f, 255, 255, 255, 255}, {-0.05f, 0.05f, 255, 255, 255, 255}};
    const unsigned idx[] = {0, 1, 2, 0, 2, 3};
    float offs[10];
    for (int i = 0; i < 5; i++) { offs[i * 2] = -0.8f + 0.4f * i; offs[i * 2 + 1] = -0.8f; }
    glBindVertexArray(vao[1]);
    glBindBuffer(GL_ARRAY_BUFFER, vbo[2]);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vert), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vert), (void *)8);
    glBindBuffer(GL_ARRAY_BUFFER, vbo[3]);
    glBufferData(GL_ARRAY_BUFFER, sizeof offs, offs, GL_STATIC_DRAW);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
    glVertexAttribDivisor(2, 1);
    GLuint ebo;
    glGenBuffers(1, &ebo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof idx, idx, GL_STATIC_DRAW);

    const char *fenv = getenv("WK_FRAMES");
    int frames = fenv ? atoi(fenv) : -1;
    const char *aenv = getenv("WK_ANGLE");
    bool running = true;
    for (int frame = 0; running && frames != 0; frame++) {
        if (frames > 0) frames--;
        SDL_Event e;
        while (SDL_PollEvent(&e))
            if (e.type == SDL_QUIT || (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE)) running = false;

        int w, h;
        SDL_GL_GetDrawableSize(win, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.0f, 0.35f, 0.4f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        float ang = aenv ? (float)atof(aenv) : frame * 0.01f;
        float c = cosf(ang), s = sinf(ang), asp = (float)h / (float)w;
        const float mvp[16] = {c * asp, s, 0, 0, -s * asp, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; // column-major
        const float ident[16] = {asp, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

        glUseProgram(prog);
        glUniformMatrix4fv(uMVP, 1, GL_FALSE, mvp);
        glUniform1f(uScale, 1.0f);
        glUniform3f(uTint, 1.0f, 1.0f, 1.0f);
        glBindVertexArray(vao[0]);
        glDrawArrays(GL_TRIANGLES, 0, 3);

        glUniformMatrix4fv(uMVP, 1, GL_FALSE, ident);
        glUniform1f(uScale, 1.5f);
        glUniform3f(uTint, 1.0f, 0.9f, 0.3f); // yellow
        glBindVertexArray(vao[1]);
        glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr, 5);

        SDL_GL_SwapWindow(win);
    }
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
