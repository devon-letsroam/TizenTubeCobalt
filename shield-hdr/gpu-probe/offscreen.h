#pragma once
#include "tegra_chroma.h"
#include "shaders.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>

inline void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "Failed: %s (GL 0x%x)\n", what, glGetError());
    exit(1);
  }
}
inline GLuint program(int mode, int W, int H) {
  GLuint p = glCreateProgram();
  GLint ok;
  char info[4096] = {};
  for (GLenum type : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
    GLuint s = glCreateShader(type);
    const char* code[] = {"#version 310 es\n",
                          type != GL_FRAGMENT_SHADER ? ""
                          : mode == 2                ? "#define BUFFER_Y\n#define TEGRA_CHROMA\n"
                          : mode == 1                ? "#define TEGRA_CHROMA\n"
                                                     : "",
                          type == GL_VERTEX_SHADER ? VERTEX : FRAGMENT};
    glShaderSource(s, 3, code, nullptr);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      glGetShaderInfoLog(s, sizeof info, nullptr, info);
      check(false, info);
    }
    glAttachShader(p, s);
    glDeleteShader(s);
  }
  glBindAttribLocation(p, 0, "aPos");
  glBindAttribLocation(p, 1, "aTex");
  glLinkProgram(p);
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    glGetProgramInfoLog(p, sizeof info, nullptr, info);
    check(false, info);
  }
  glUseProgram(p);
  glUniform1i(glGetUniformLocation(p, "uY"), mode == 2 ? 7 : 0);
  glUniform1i(glGetUniformLocation(p, "uU"), 1);
  glUniform1i(glGetUniformLocation(p, "uV"), 2);
  glUniform2f(glGetUniformLocation(p, "uLumaSize"), W, H);
  glUniform2f(glGetUniformLocation(p, "uChromaSize"), W / 2, H / 2);
  for (auto name : {"uHdrOutput", "uTransfer", "uBt2020"})
    glUniform1i(glGetUniformLocation(p, name), 1);
  glUniform1i(glGetUniformLocation(p, "uFullRange"), 0);
  glUniform1f(glGetUniformLocation(p, "uPeakNits"), 1000.f);
  return p;
}

// Shared by both diagnostics. The renderer assumes limited-range BT.2020 PQ.
struct Offscreen {
  EGLDisplay d;
  EGLSurface s;
  EGLContext ctx;
  GLuint p[3], y, uv[4];

  Offscreen(int W, int H) {
    d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    check(eglInitialize(d, nullptr, nullptr), "eglInitialize");
    EGLConfig config;
    EGLint n, attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                         EGL_NONE};
    check(eglChooseConfig(d, attrs, &config, 1, &n) && n == 1, "config");
    EGLint size[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE},
           version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    s = eglCreatePbufferSurface(d, config, size);
    ctx = eglCreateContext(d, config, EGL_NO_CONTEXT, version);
    check(eglMakeCurrent(d, s, s, ctx), "context");
    printf("%s %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    for (int i = 0; i < 3; ++i) p[i] = program(i, W, H);
    GLuint fbo, rbo, vbo;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenRenderbuffers(1, &rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, rbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGB10_A2, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rbo);
    check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "RGB10_A2");
    glViewport(0, 0, W, H);
    const float quad[] = {-1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1, 1, 1, 1, 1};
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    for (int i = 0; i < 2; i++) {
      glVertexAttribPointer(i, 2, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<void*>(8L * i));
      glEnableVertexAttribArray(i);
    }
    glGenTextures(1, &y);
    glBindTexture(GL_TEXTURE_2D, y);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R16UI, W, H);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    check(createChromaViews(W / 2, H / 2, uv), "createChromaViews");
  }
  ~Offscreen() {
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, ctx);
    eglDestroySurface(d, s);
    eglTerminate(d);
  }
};
