#include <GLES2/gl2.h>
#include <e32base.h>
#include <atomic>
#include <cstring>

TInt PhoneRecord(const char* name, TInt result);
TInt RunAudio();

#include "symbian/api/display/gles_window_context.h"
#include "symbian/api/display/window_surface.h"

namespace display = symbian::api::display;

namespace {
std::atomic<bool> stop{false};
std::atomic<bool> playing{false};
std::atomic<bool> overlap{false};

TInt Record(const TDesC8& step, TInt result) {
  TBuf8<80> label(step);
  label.ZeroTerminate();
  return PhoneRecord(reinterpret_cast<const char*>(label.Ptr()), result);
}

const char kVertex[] =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  v_uv = a_uv;\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

const char kFragment[] =
    "precision mediump float;\n"
    "uniform sampler2D u_tex;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  gl_FragColor = texture2D(u_tex, v_uv);\n"
    "}\n";

TInt Compile(GLenum type, const char* source, GLuint& shader) {
  shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  return ok ? glGetError() : KErrGeneral;
}

#define STEP(name, expression)                \
  do {                                        \
    TInt err = Record(_L8("begin " name), 0); \
    if (err)                                  \
      return err;                             \
    err = Record(_L8(name), (expression));    \
    if (err)                                  \
      return err;                             \
  } while (false)

TInt Render() {
  if (Record(_L8("begin window"), 0)) {
    return KErrWrite;
  }
  auto window = display::WindowSurface::CreateUnique(
      "OoT GPU", display::WindowSurfaceOptions{.multi_touch = true,
                                               .prefer_landscape = true});
  if (!window.ok()) {
    return Record(_L8("window"), static_cast<TInt>(window.status().code()));
  }
  if (Record(_L8("window OK, begin context"), 0)) {
    return KErrWrite;
  }
  auto context = display::GlesWindowContext::CreateUnique(window->get(), 2);
  if (!context.ok()) {
    return Record(_L8("context"), static_cast<TInt>(context.status().code()));
  }
  STEP("current", static_cast<TInt>((*context)->MakeCurrent().code()));
  STEP("interval", static_cast<TInt>((*context)->SetSwapInterval(0).code()));
  GLuint vs, fsid;
  STEP("vertex", Compile(GL_VERTEX_SHADER, kVertex, vs));
  STEP("fragment", Compile(GL_FRAGMENT_SHADER, kFragment, fsid));
  if (Record(_L8("begin link"), 0)) {
    return KErrWrite;
  }
  const auto program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fsid);
  glBindAttribLocation(program, 0, "a_pos");
  glBindAttribLocation(program, 1, "a_uv");
  glLinkProgram(program);
  GLint ok = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  STEP("linked", ok ? glGetError() : KErrGeneral);
  glUseProgram(program);
  glUniform1i(glGetUniformLocation(program, "u_tex"), 0);
  GLint view[4];
  glGetIntegerv(GL_VIEWPORT, view);
  const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  const bool packed = extensions && std::strstr(extensions, "GL_OES_packed_depth_stencil");
  STEP("caps", glGetError());
  GLuint textures[5], fb[2], depth[2];
  glGenTextures(5, textures);
  glGenFramebuffers(2, fb);
  glGenRenderbuffers(2, depth);
  const int widths[] = {288, 240, 240, 480, 240};
  const int heights[] = {288, 400, 320, 400, 320};
  const GLenum types[] = {GL_UNSIGNED_SHORT_4_4_4_4, GL_UNSIGNED_SHORT_5_6_5,
                          GL_UNSIGNED_SHORT_5_6_5, GL_UNSIGNED_BYTE, GL_UNSIGNED_BYTE};
  static GLushort pixels[288 * 288];
  for (auto& pixel : pixels) {
    pixel = 0x0b9f;
  }
  STEP("alloc_begin", glGetError());
  for (int i = 0; i < 5; ++i) {
    glBindTexture(GL_TEXTURE_2D, textures[i]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const GLenum format = (i == 1 || i == 2) ? GL_RGB : GL_RGBA;
    glTexImage2D(GL_TEXTURE_2D, 0, format, widths[i], heights[i], 0, format,
                 types[i], i == 0 ? pixels : nullptr);
    STEP("texture", glGetError());
  }
  const GLfloat verts[] = {-1, -1, 1, -1, -1, 1, 1, 1};
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, verts);
  glVertexAttrib2f(1, 0.5f, 0.5f);
  STEP("targets", PhoneRecord(packed ? "depth24_stencil8" : "depth16", 0));
  glEnable(GL_DEPTH_TEST);
  for (int i = 0; i < 2; ++i) {
    const int w = widths[3 + i], h = heights[3 + i];
    glBindFramebuffer(GL_FRAMEBUFFER, fb[i]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, textures[3 + i], 0);
    glBindRenderbuffer(GL_RENDERBUFFER, depth[i]);
    glRenderbufferStorage(GL_RENDERBUFFER, packed ? 0x88F0 : GL_DEPTH_COMPONENT16, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth[i]);
    if (packed) {
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth[i]);
    }
    STEP("attachments", glGetError());
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    STEP("complete", status == GL_FRAMEBUFFER_COMPLETE ? 0 : status ? status : KErrGeneral);
    glViewport(0, 0, w, h);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    if (i) {
      for (auto& pixel : pixels) {
        pixel = 0xf90f;
      }
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 288, 288, GL_RGBA,
                      GL_UNSIGNED_SHORT_4_4_4_4, pixels);
    }
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    STEP("offscreen_draw", glGetError());
    GLubyte sample[4] = {};
    glReadPixels(w / 2, h / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, sample);
    STEP("readback", glGetError());
    const bool good = i ? sample[0] > 240 && sample[1] > 130 && sample[2] < 16
                        : sample[0] < 16 && sample[1] > 160 && sample[2] > 130;
    STEP("pixel", good ? 0 : KErrCorrupt);
  }
  glDisable(GL_DEPTH_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  auto present = [&]() {
    const int half = view[2] / 2;
    for (int i = 0; i < 2; ++i) {
      glViewport(i * half, 0, i ? view[2] - half : half, view[3]);
      glBindTexture(GL_TEXTURE_2D, textures[3 + i]);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
  };
  present();
  STEP("draw", glGetError());
  STEP("swap", static_cast<TInt>((*context)->Swap().code()));
  RThread::Rendezvous(KErrNone);
  for (TInt frame = 0; frame < 360 && !stop.load(); ++frame) {
    const bool active = playing.load();
    present();
    const TInt error = glGetError();
    if (error) {
      return PhoneRecord("repeat_draw", error);
    }
    const TInt swap = static_cast<TInt>((*context)->Swap().code());
    if (swap) {
      return PhoneRecord("repeat_swap", swap);
    }
    if (active && playing.load() && !overlap.exchange(true)) {
      PhoneRecord("swap_during_audio", 0);
    }
    User::After(33000);
  }
  if (Record(_L8("begin cleanup"), 0)) {
    return KErrWrite;
  }
  glDeleteFramebuffers(2, fb);
  glDeleteRenderbuffers(2, depth);
  glDeleteTextures(5, textures);
  glDeleteShader(vs);
  glDeleteShader(fsid);
  glUseProgram(0);
  glDeleteProgram(program);
  return Record(_L8("release"), glGetError());
}

TInt Worker(TAny*) {
  CTrapCleanup* cleanup = CTrapCleanup::New();
  TInt err = cleanup ? Render() : KErrNoMemory;
  delete cleanup;
  return PhoneRecord("gpu_exit", err);
}
}  // namespace

void MarkPlayback(bool active) {
  playing.store(active);
}

TInt RunCombined() {
  RThread gpu;
  TInt err = gpu.Create(_L("checkgpu"), Worker, 0x10000, nullptr, nullptr);
  if (err) {
    return PhoneRecord("gpu_create", err);
  }
  TRequestStatus ready, done;
  gpu.Rendezvous(ready);
  gpu.Logon(done);
  gpu.Resume();
  User::WaitForRequest(ready);
  err = ready.Int();
  if (!err && done == KRequestPending) {
    err = RunAudio();
  }
  stop.store(true);
  User::WaitForRequest(done);
  if (!err) {
    err = gpu.ExitType() == EExitPanic ? KErrDied : done.Int();
  }
  gpu.Close();
  if (!err && !overlap.load()) {
    err = KErrNotReady;
  }
  return PhoneRecord("combined", err);
}
