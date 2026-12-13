// Generated inputs live only in the private build directory.
struct DrawCase {
  int id, indices;
  const char *name, *vs, *frag;
};
#include "cases.h"

namespace {

void Log(const char* label, int value) {
  TPtrC8 text(reinterpret_cast<const TUint8*>(label));
  if (Record(text.Left(80), value) != value) RProcess().Kill(KErrWrite);
}

unsigned Micros() {
  TTime now;
  now.UniversalTime();
  return static_cast<unsigned>(now.Int64());
}

void Info(GLuint object, bool program) {
  char buf[2048] = {};
  GLsizei n = 0;
  if (program) glGetProgramInfoLog(object, sizeof(buf), &n, buf);
  else glGetShaderInfoLog(object, sizeof(buf), &n, buf);
  Log("info_bytes", n);
  for (int i = 0; i < n; i += 72) {
    char part[73] = {};
    for (int j = 0; j < 72 && i + j < n; ++j) {
      unsigned char c = buf[i + j];
      part[j] = c >= 32 && c < 127 ? c : ' ';
    }
    Log(part, i);
  }
}

TInt DrawWatchdog(TAny*) {
  User::After(60000000);
  RProcess().Kill(KErrTimedOut);
  return KErrNone;
}

void StartWatchdog() {
  RThread thread;
  if (thread.Create(_L("draw-stop"), DrawWatchdog, 0x4000, nullptr, nullptr) ==
      KErrNone) {
    thread.Resume();
    thread.Close();
  }
}

struct DrawEnv {
  GLuint fbo = 0;
  GLuint color_tex = 0;
  GLuint depth_rb = 0;
  GLuint tex[3] = {};
  GLuint fog_tex = 0;
  GLuint lights_tex = 0;
};

TInt InitEnv(DrawEnv& env) {
  env = {};
  glGenTextures(1, &env.color_tex);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, env.color_tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 480, 400, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, nullptr);

  glGenRenderbuffers(1, &env.depth_rb);
  glBindRenderbuffer(GL_RENDERBUFFER, env.depth_rb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, 480, 400);

  glGenFramebuffers(1, &env.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, env.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         env.color_tex, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                            GL_RENDERBUFFER, env.depth_rb);
  const GLenum fb_status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (fb_status != GL_FRAMEBUFFER_COMPLETE) {
    Log("fbo_incomplete", fb_status);
    return KErrGeneral;
  }

  static uint8_t tex64[64 * 64 * 4];
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 64; ++x) {
      const int idx = (y * 64 + x) * 4;
      const uint8_t v = static_cast<uint8_t>((x * 3 + y * 5) & 255);
      tex64[idx + 0] = v;
      tex64[idx + 1] = static_cast<uint8_t>(255 - v);
      tex64[idx + 2] = 128;
      tex64[idx + 3] = 255;
    }
  }
  glGenTextures(3, env.tex);
  for (int i = 0; i < 3; ++i) {
    glActiveTexture(GL_TEXTURE0 + i);
    glBindTexture(GL_TEXTURE_2D, env.tex[i]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, tex64);
  }

  static uint8_t fog[256];
  std::memset(fog, 255, sizeof(fog));
  glGenTextures(1, &env.fog_tex);
  glActiveTexture(GL_TEXTURE3);
  glBindTexture(GL_TEXTURE_2D, env.fog_tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, 256, 1, 0, GL_LUMINANCE,
               GL_UNSIGNED_BYTE, fog);

  static uint8_t lights[256 * 32 * 4] = {};
  glGenTextures(1, &env.lights_tex);
  glActiveTexture(GL_TEXTURE4);
  glBindTexture(GL_TEXTURE_2D, env.lights_tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 32, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, lights);

  glActiveTexture(GL_TEXTURE0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (const GLenum err = glGetError()) {
    Log("init_env_error", err);
    return KErrGeneral;
  }
  return KErrNone;
}

void DestroyEnv(DrawEnv& env) {
  if (env.fbo) glDeleteFramebuffers(1, &env.fbo);
  if (env.depth_rb) glDeleteRenderbuffers(1, &env.depth_rb);
  if (env.color_tex) glDeleteTextures(1, &env.color_tex);
  if (env.tex[0]) glDeleteTextures(3, env.tex);
  if (env.fog_tex) glDeleteTextures(1, &env.fog_tex);
  if (env.lights_tex) glDeleteTextures(1, &env.lights_tex);
  env = {};
}

constexpr int kVertCount = 64;
GLfloat kVerts[8][kVertCount][4];
GLushort kIndices[1200];
GLfloat kUniformC[96 * 4];
GLfloat kUniformCB[60 * 4];
GLfloat kUniformCS[36 * 4];
GLfloat kUniformCN[60 * 3];
GLfloat kUniformU[96 * 4];
GLfloat kZeros[6 * 4];

void InitStaticInputs() {
  static const GLfloat quad[4][4] = {
      {-0.5f, -0.5f, 0.2f, 1.0f},
      {0.5f, -0.5f, 0.2f, 1.0f},
      {0.5f, 0.5f, 0.2f, 1.0f},
      {-0.5f, 0.5f, 0.2f, 1.0f},
  };
  for (int i = 0; i < kVertCount; ++i) {
    std::memcpy(kVerts[0][i], quad[i & 3], sizeof(quad[0]));
    kVerts[1][i][0] = 0.0f;
    kVerts[1][i][1] = 0.0f;
    kVerts[1][i][2] = 1.0f;
    kVerts[1][i][3] = 0.0f;
    for (int a = 2; a <= 5; ++a) {
      kVerts[a][i][0] = 0.5f;
      kVerts[a][i][1] = 0.5f;
      kVerts[a][i][2] = 0.0f;
      kVerts[a][i][3] = 1.0f;
    }
    // Keep bone indices at 0 so c[20 + a0.x] always stays in bounds.
    std::memset(kVerts[6][i], 0, sizeof(kVerts[6][i]));
    kVerts[7][i][0] = 1.0f;
    kVerts[7][i][1] = 0.0f;
    kVerts[7][i][2] = 0.0f;
    kVerts[7][i][3] = 0.0f;
  }
  static const GLushort tri[6] = {0, 1, 2, 0, 2, 3};
  for (int i = 0; i < 1200; ++i) {
    kIndices[i] = tri[i % 6];
  }
  std::memset(kUniformC, 0, sizeof(kUniformC));
  for (int row = 0; row < 4; ++row) kUniformC[row * 4 + row] = 1.0f;
  for (int row = 0; row < 3; ++row) kUniformC[(4 + row) * 4 + row] = 1.0f;
  for (int row = 0; row < 3; ++row) kUniformC[(20 + row) * 4 + row] = 1.0f;
  for (int k = 0; k < 4; ++k) kUniformC[90 * 4 + k] = 1.0f;
  kUniformC[93 * 4 + 1] = 1.0f;
  kUniformC[93 * 4 + 3] = 1.0f;
  kUniformC[94 * 4 + 3] = 1.0f;
  kUniformC[95 * 4 + 1] = 1.0f;
  std::memcpy(kUniformCB, kUniformC + 20 * 4, sizeof(kUniformCB));
  std::memcpy(kUniformCS, kUniformC, 20 * 4 * sizeof(GLfloat));
  std::memcpy(kUniformCS + 20 * 4, kUniformC + 80 * 4,
              16 * 4 * sizeof(GLfloat));
  for (int i = 0; i < 60; ++i) {
    kUniformCN[i * 3 + 0] = kUniformCB[i * 4 + 0];
    kUniformCN[i * 3 + 1] = kUniformCB[i * 4 + 1];
    kUniformCN[i * 3 + 2] = kUniformCB[i * 4 + 2];
  }
  for (int i = 0; i < 96 * 4; ++i) {
    kUniformU[i] = 0.01f;
  }
  kUniformU[95 * 4 + 0] = 0.0f;
  std::memset(kZeros, 0, sizeof(kZeros));
}

}  // namespace

TInt DrawBatch(display::WindowSurface* window,
               std::unique_ptr<display::GlesWindowContext>& ctx,
               int* out_failures) {
  StartWatchdog();
  InitStaticInputs();
  Log("draw_id", kDrawId);
  for (auto id :
       {GL_VENDOR, GL_RENDERER, GL_VERSION, GL_SHADING_LANGUAGE_VERSION}) {
    const auto* value = glGetString(id);
    if (value) Log(reinterpret_cast<const char*>(value), id);
    Log("identity_error", glGetError());
  }

  DrawEnv env;
  TInt init_err = InitEnv(env);
  if (init_err) return init_err;

  constexpr int count = sizeof(cases) / sizeof(DrawCase);
  Log("total", count);
  int failures = 0;

  for (const auto& c : cases) {
    Log("case", c.id);
    GLuint vs = 0, frag = 0, prog = 0;
    int status = 0;
    GLenum gl_err = 0;
    unsigned link_us = 0;
    unsigned draw_us = 0;

    auto compile = [&](GLenum type, const char* source, GLuint& shader) {
      shader = glCreateShader(type);
      glShaderSource(shader, 1, &source, nullptr);
      glCompileShader(shader);
      GLint ok = 0;
      glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
      if (!ok) Info(shader, false);
      return ok;
    };

    if (!compile(GL_VERTEX_SHADER, c.vs, vs)) {
      status = 1;
    } else if (!compile(GL_FRAGMENT_SHADER, c.frag, frag)) {
      status = 2;
    } else {
      prog = glCreateProgram();
      glAttachShader(prog, vs);
      glAttachShader(prog, frag);
      for (int i = 0; i < 8; ++i) {
        const char name[] = {'v', static_cast<char>('0' + i), 0};
        glBindAttribLocation(prog, i, name);
      }
      const unsigned link_start = Micros();
      glLinkProgram(prog);
      GLint ok = 0;
      glGetProgramiv(prog, GL_LINK_STATUS, &ok);
      link_us = Micros() - link_start;
      if (!ok) {
        status = 3;
        Info(prog, true);
      } else {
        GLint c_count = 96, cb_count = 60, cs_count = 36, cn_count = 60;
        GLint u_count = 96, const_count = 6, border_count = 3;
        GLint active = 0;
        glGetProgramiv(prog, GL_ACTIVE_UNIFORMS, &active);
        for (GLint i = 0; i < active; ++i) {
          char name[64] = {};
          GLint size = 0;
          GLenum type = 0;
          GLsizei length = 0;
          glGetActiveUniform(prog, i, sizeof(name), &length, &size, &type,
                             name);
          if (size <= 0) continue;
          if (char* bracket = std::strchr(name, '[')) *bracket = '\0';
          if (type == GL_FLOAT_VEC4) {
            if (!std::strcmp(name, "c") && size < c_count) c_count = size;
            else if (!std::strcmp(name, "cb") && size < cb_count)
              cb_count = size;
            else if (!std::strcmp(name, "cs") && size < cs_count)
              cs_count = size;
            else if (!std::strcmp(name, "u") && size < u_count) u_count = size;
            else if (!std::strcmp(name, "u_const") && size < const_count)
              const_count = size;
            else if (!std::strcmp(name, "u_border") && size < border_count)
              border_count = size;
          } else if (type == GL_FLOAT_VEC3) {
            if (!std::strcmp(name, "cn") && size < cn_count) cn_count = size;
          }
        }

        glBindFramebuffer(GL_FRAMEBUFFER, env.fbo);
        glViewport(0, 0, 480, 400);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDisable(GL_STENCIL_TEST);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        glUseProgram(prog);
        GLint loc = glGetUniformLocation(prog, "c");
        if (loc >= 0 && c_count > 0) glUniform4fv(loc, c_count, kUniformC);
        loc = glGetUniformLocation(prog, "cb");
        if (loc >= 0 && cb_count > 0) glUniform4fv(loc, cb_count, kUniformCB);
        loc = glGetUniformLocation(prog, "cs");
        if (loc >= 0 && cs_count > 0) glUniform4fv(loc, cs_count, kUniformCS);
        loc = glGetUniformLocation(prog, "cn");
        if (loc >= 0 && cn_count > 0) glUniform3fv(loc, cn_count, kUniformCN);
        loc = glGetUniformLocation(prog, "u");
        if (loc >= 0 && u_count > 0) glUniform4fv(loc, u_count, kUniformU);
        loc = glGetUniformLocation(prog, "u_depth");
        if (loc >= 0) glUniform2f(loc, -1.0f, 0.0f);
        loc = glGetUniformLocation(prog, "u_const");
        if (loc >= 0 && const_count > 0)
          glUniform4fv(loc, const_count, kZeros);
        loc = glGetUniformLocation(prog, "u_buffer_color");
        if (loc >= 0) glUniform4f(loc, 0.0f, 0.0f, 0.0f, 0.0f);
        loc = glGetUniformLocation(prog, "u_alpha_ref");
        if (loc >= 0) glUniform1f(loc, 0.0f);
        loc = glGetUniformLocation(prog, "u_border");
        if (loc >= 0 && border_count > 0)
          glUniform4fv(loc, border_count, kZeros);
        loc = glGetUniformLocation(prog, "u_fog_color");
        if (loc >= 0) glUniform3f(loc, 0.0f, 0.0f, 0.0f);
        loc = glGetUniformLocation(prog, "u_gas");
        if (loc >= 0) glUniform2f(loc, 1.0f, 0.0f);
        loc = glGetUniformLocation(prog, "offset");
        if (loc >= 0) glUniform1i(loc, 0);

        for (int i = 0; i < 3; ++i) {
          const char name[] = {'u', '_', 't', 'e', 'x',
                               static_cast<char>('0' + i), 0};
          loc = glGetUniformLocation(prog, name);
          if (loc >= 0) glUniform1i(loc, i);
          glActiveTexture(GL_TEXTURE0 + i);
          glBindTexture(GL_TEXTURE_2D, env.tex[i]);
        }
        loc = glGetUniformLocation(prog, "u_fog");
        if (loc >= 0) glUniform1i(loc, 3);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, env.fog_tex);
        loc = glGetUniformLocation(prog, "u_lights");
        if (loc >= 0) glUniform1i(loc, 4);
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, env.lights_tex);
        glActiveTexture(GL_TEXTURE0);

        for (int i = 0; i < 8; ++i) {
          glDisableVertexAttribArray(i);
          const char name[] = {'v', static_cast<char>('0' + i), 0};
          const GLint aloc = glGetAttribLocation(prog, name);
          if (aloc >= 0) {
            glEnableVertexAttribArray(aloc);
            glVertexAttribPointer(aloc, 4, GL_FLOAT, GL_FALSE, 0, kVerts[i]);
          }
        }

        const GLenum pre_err = glGetError();
        if (pre_err != GL_NO_ERROR) {
          status = 4;
          gl_err = pre_err;
        } else {
          const int nidx = c.indices > 1200 ? 1200 : c.indices;
          const unsigned draw_start = Micros();
          glDrawElements(GL_TRIANGLES, nidx, GL_UNSIGNED_SHORT, kIndices);
          glFinish();
          const GLenum derr = glGetError();
          draw_us = Micros() - draw_start;
          if (derr != GL_NO_ERROR) {
            status = 5;
            gl_err = derr;
          }
        }

        for (int i = 0; i < 8; ++i) glDisableVertexAttribArray(i);
        glUseProgram(0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
      }
    }

    if (gl_err == GL_NO_ERROR) {
      if (prog) {
        glDetachShader(prog, vs);
        glDetachShader(prog, frag);
        glDeleteProgram(prog);
      }
      if (vs) glDeleteShader(vs);
      if (frag) glDeleteShader(frag);
      const GLenum clean_err = glGetError();
      if (clean_err != GL_NO_ERROR) {
        gl_err = clean_err;
        if (!status) status = 4;
      }
    }

    if (status) ++failures;
    Log("result", status);
    Log("gl_err", static_cast<int>(gl_err));
    Log("link_us", static_cast<int>(link_us));
    Log("draw_us", static_cast<int>(draw_us));

    if (gl_err != GL_NO_ERROR) {
      Log("reset_ctx", c.id);
      // GL_OUT_OF_MEMORY leaves context state undefined; recreate the context.
      env = {};
      ctx->Close();
      ctx.reset();
      auto next = display::GlesWindowContext::CreateUnique(window, 2);
      TInt rc =
          next.ok() ? KErrNone : static_cast<TInt>(next.status().code());
      if (!rc) rc = static_cast<TInt>((*next)->MakeCurrent().code());
      if (!rc) rc = static_cast<TInt>((*next)->SetSwapInterval(0).code());
      if (!rc) {
        ctx = std::move(*next);
        rc = InitEnv(env);
      }
      Log("reset_status", rc);
      if (rc) {
        Log("reset_failed", c.id);
        if (out_failures) *out_failures = failures;
        return rc;
      }
    }
  }

  DestroyEnv(env);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  for (int i = 0; i < 8; ++i) glDisableVertexAttribArray(i);
  Log("failures", failures);
  Log("complete", count);
  if (out_failures) *out_failures = failures;
  return KErrNone;
}
