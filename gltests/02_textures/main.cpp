// wkgl test 2: textures, samplers, framebuffer objects, shadow samplers.
// Expected picture (same on desktop OpenGL ES and on Wii U):
//   left    2x2 texture: blue top-left, white top-right, red bottom-left, green bottom-right
//   centre  a framebuffer texture: grey, yellow triangle pointing UP, small red square bottom-left
//   right   shadow lookup: left half dark, right half bright
//   bottom  bar fading from black (left) to red (right), from a one-channel texture
// On desktop, WK_DUMP=file.ppm saves the frame for comparison.
#include <SDL2/SDL.h>
#include <GLES3/gl3.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

static const char *VS_RECT = R"(#version 300 es
precision highp float;
layout(location=0) in vec2 aPos;
uniform vec4 uRect;
uniform float uZ;
out vec2 vUV;
void main(){ vUV = aPos; gl_Position = vec4(mix(uRect.xy, uRect.zw, aPos), uZ, 1.0); }
)";
static const char *FS_COL = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform vec4 uColor;
out vec4 fragColor;
void main(){ fragColor = uColor; }
)";
static const char *FS_TEX = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform sampler2D uTex;
uniform float uRedOnly;
out vec4 fragColor;
void main(){ vec4 t = texture(uTex, vUV); fragColor = uRedOnly > 0.5 ? vec4(t.r, 0.0, 0.0, 1.0) : t; }
)";
static const char *FS_SHADOW = R"(#version 300 es
precision highp float;
precision highp sampler2DShadow;
in vec2 vUV;
uniform sampler2DShadow uShadow;
uniform float uRef;
out vec4 fragColor;
void main(){ float s = texture(uShadow, vec3(vUV, uRef)); fragColor = vec4(vec3(0.15 + 0.8 * s), 1.0); }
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

static void rect(GLuint prog, float x0, float y0, float x1, float y1, float z, int first, int count) {
    glUniform4f(glGetUniformLocation(prog, "uRect"), x0, y0, x1, y1);
    glUniform1f(glGetUniformLocation(prog, "uZ"), z);
    glDrawArrays(GL_TRIANGLES, first, count);
}

int main(int, char **) {
    SDL_Init(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_Window *win = SDL_CreateWindow("wkgl textures", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720, SDL_WINDOW_OPENGL);
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!win || !ctx) { SDL_Log("no GL context: %s", SDL_GetError()); return 1; }
    SDL_GL_SetSwapInterval(1);

    GLuint pCol = program(VS_RECT, FS_COL), pTex = program(VS_RECT, FS_TEX), pShadow = program(VS_RECT, FS_SHADOW);

    // unit quad (two CCW triangles) followed by an upward-pointing CCW triangle
    const float verts[] = {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 0.5f, 0.9f, 0.1f, 0.1f, 0.9f, 0.1f};
    GLuint vao, vbo;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);

    GLuint tex[4];
    glGenTextures(4, tex);
    // 0: 2x2 RGBA, first row red|green, second row blue|white
    const unsigned char px[] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // 1: 5x1 one-channel ramp (odd width checks row alignment handling)
    const unsigned char ramp[] = {0, 64, 128, 192, 255};
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, tex[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 5, 1, 0, GL_RED, GL_UNSIGNED_BYTE, ramp);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // 2: colour render target, 3: depth render target
    glBindTexture(GL_TEXTURE_2D, tex[2]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, tex[3]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 256, 256, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);

    GLuint fbo[2];
    glGenFramebuffers(2, fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[2], 0);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[1]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, tex[3], 0);
    GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    const char *fenv = getenv("WK_FRAMES");
    int frames = fenv ? atoi(fenv) : -1;
    bool running = true;
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    for (int frame = 0; running && frames != 0; frame++) {
        if (frames > 0) frames--;
        SDL_Event e;
        while (SDL_PollEvent(&e))
            if (e.type == SDL_QUIT || (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE)) running = false;

        // pass 1: colour framebuffer
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
        glViewport(0, 0, 256, 256);
        glDisable(GL_DEPTH_TEST);
        glClearColor(0.3f, 0.3f, 0.3f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(pCol);
        glUniform4f(glGetUniformLocation(pCol, "uColor"), 1.0f, 0.9f, 0.2f, 1.0f);
        rect(pCol, -1, -1, 1, 1, 0, 6, 3);
        glUniform4f(glGetUniformLocation(pCol, "uColor"), 1.0f, 0.0f, 0.0f, 1.0f);
        rect(pCol, -1, -1, -0.6f, -0.6f, 0, 0, 6);

        // pass 2: depth framebuffer, a quad at depth 0.5 over the left half
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[1]);
        glViewport(0, 0, 256, 256);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT);
        rect(pCol, -1, -1, 0, 1, 0.0f, 0, 6);

        // main pass
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        int w, h;
        SDL_GL_GetDrawableSize(win, &w, &h);
        glViewport(0, 0, w, h);
        glDisable(GL_DEPTH_TEST);
        glClearColor(0.05f, 0.1f, 0.2f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        glUseProgram(pTex);
        glUniform1i(glGetUniformLocation(pTex, "uTex"), 0);
        glActiveTexture(GL_TEXTURE0);
        glUniform1f(glGetUniformLocation(pTex, "uRedOnly"), 0.0f);
        glBindTexture(GL_TEXTURE_2D, tex[0]);
        rect(pTex, -0.9f, -0.4f, -0.4f, 0.5f, 0, 0, 6);
        glBindTexture(GL_TEXTURE_2D, tex[2]);
        rect(pTex, -0.25f, -0.4f, 0.25f, 0.5f, 0, 0, 6);
        glUniform1f(glGetUniformLocation(pTex, "uRedOnly"), 1.0f);
        glBindTexture(GL_TEXTURE_2D, tex[1]);
        rect(pTex, -0.9f, -0.9f, 0.9f, -0.7f, 0, 0, 6);

        glUseProgram(pShadow);
        glUniform1i(glGetUniformLocation(pShadow, "uShadow"), 1);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, tex[3]);
        glUniform1f(glGetUniformLocation(pShadow, "uRef"), 0.75f);
        rect(pShadow, 0.4f, -0.4f, 0.9f, 0.5f, 0, 0, 6);
        glActiveTexture(GL_TEXTURE0);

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
