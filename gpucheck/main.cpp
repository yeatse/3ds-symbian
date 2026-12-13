#include <GLES2/gl2.h>
#ifdef OOT_GPU_BINARY
#include <EGL/egl.h>
#include <cstring>
#endif
#ifdef OOT_GPU_DRAW
#include <cstring>
#include <memory>
#endif
#include <e32base.h>
#include <f32file.h>

#include "symbian/api/display/gles_window_context.h"
#include "symbian/api/display/window_surface.h"

namespace display = symbian::api::display;

namespace {
RFs fs;
RFile logFile;

TInt Record(const TDesC8& step, TInt result) {
  TBuf8<96> line;
  line.Copy(step);
  line.Append(_L8(" "));
  line.AppendNum(result);
  line.Append(_L8("\r\n"));
  TInt error = logFile.Write(line);
  if (!error) {
    error = logFile.Flush();
  }
  return error ? error : result;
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

#ifdef OOT_GPU_BATCH
#include "batch.inc"
#endif

#ifdef OOT_GPU_DRAW
#include "draw.inc"
#endif

#ifdef OOT_GPU_BINARY
#include "binary.inc"
#endif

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
#ifdef OOT_GPU_BATCH
  const TInt result = Batch();
  if (result && result != KErrGeneral) return result;
  glClearColor(0.02f, result ? 0.08f : 0.45f, 0.35f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  STEP("batch_swap", static_cast<TInt>((*context)->Swap().code()));
  glFinish();
  STEP("batch_finish", glGetError());
  User::After(900000);
  return result;
#endif
#ifdef OOT_GPU_DRAW
  std::unique_ptr<display::GlesWindowContext> ctx = std::move(*context);
  int failures = 0;
  const TInt result = DrawBatch(window->get(), ctx, &failures);
  if (result) return result;
  if (ctx && ctx->is_open()) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    auto sz = ctx->SurfaceSize();
    if (sz.ok()) {
      glViewport(0, 0, sz->width, sz->height);
    }
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.02f, failures ? 0.08f : 0.45f, 0.35f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    STEP("draw_swap", static_cast<TInt>(ctx->Swap().code()));
    glFinish();
    STEP("draw_finish", glGetError());
    User::After(900000);
    ctx->Close();
  }
  return KErrNone;
#endif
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
#ifdef OOT_GPU_BINARY
  STEP("binary_test", BinaryTest(program));
  glDeleteProgram(program);
  glDeleteShader(vs);
  glDeleteShader(fsid);
  return glGetError();
#endif
  glUseProgram(program);
  glUniform1i(glGetUniformLocation(program, "u_tex"), 0);
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  const GLubyte pixel[] = {0, 180, 140, 255};
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               pixel);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  STEP("texture", glGetError());
  const GLfloat verts[] = {-1, -1, 1, -1, -1, 1, 1, 1};
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, verts);
  glVertexAttrib2f(1, 0.5f, 0.5f);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  STEP("draw", glGetError());
  STEP("swap", static_cast<TInt>((*context)->Swap().code()));
  User::After(1800000);
  if (Record(_L8("begin cleanup"), 0)) {
    return KErrWrite;
  }
  glDeleteTextures(1, &tex);
  glDeleteShader(vs);
  glDeleteShader(fsid);
  glUseProgram(0);
  glDeleteProgram(program);
  return Record(_L8("release"), glGetError());
}

TInt Worker(TAny*) {
  TInt err = fs.Connect();
  if (!err) {
#ifdef OOT_GPU_BINARY
    err = logFile.Replace(fs, _L("E:\\ootbinary.txt"), EFileWrite);
#elif defined(OOT_GPU_DRAW)
    err = logFile.Replace(fs, _L("E:\\ootdraw.txt"), EFileWrite);
#elif defined(OOT_GPU_LIMITS)
    err = logFile.Replace(fs, _L("E:\\ootlimits.txt"), EFileWrite);
#elif defined(OOT_GPU_BATCH)
    err = logFile.Replace(fs, _L("E:\\ootbatch.txt"), EFileWrite);
#else
    err = logFile.Replace(fs, _L("E:\\ootgpu.txt"), EFileWrite);
#endif
  }
  if (!err) {
    CTrapCleanup* cleanup = CTrapCleanup::New();
    err = cleanup ? Render() : Record(_L8("cleanup stack"), KErrNoMemory);
    delete cleanup;
    if (!err) {
      err = Record(_L8("PASS"), 0);
    }
  }
  logFile.Close();
  fs.Close();
  return err;
}
}  // namespace

int main() {
  RThread thread;
  TInt err = thread.Create(_L("gpu"), Worker, 0x10000, nullptr, nullptr);
  if (err) {
    return err;
  }
  TRequestStatus done;
  thread.Logon(done);
  thread.Resume();
  User::WaitForRequest(done);
  thread.Close();
  return done.Int();
}
