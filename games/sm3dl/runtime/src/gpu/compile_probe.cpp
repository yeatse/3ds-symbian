#include "gpu/compile_probe.h"

#include <algorithm>
#include <string>
#include <vector>

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <e32std.h>

#include "gpu/perf_stats.h"

namespace ctr::gpu {
namespace {

constexpr int kBaselineRounds = 60, kMaxRounds = 2000;

struct Job {
  std::string vertex, fragment;
  const warmup::Entry* entry;
  GLuint shaders[2] = {}, program = 0;
};

// A 16x16 target and buffers of zeros for the warmup's vertex layouts. Arrays in
// buffers cost the driver no copy, so only the program is timed.
class Scene {
 public:
  Scene() {
    glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture_, 0);
  }
  ~Scene() {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo_);
    glDeleteTextures(1, &texture_);
  }

  void Draw(GLuint program, const warmup::DrawState& s) {
    static const uint8_t zeros[warmup::kMaxAttributes][3 * warmup::kMaxStride] = {};
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, 16, 16);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    s.blend ? glEnable(GL_BLEND) : glDisable(GL_BLEND);
    glBlendFuncSeparate(s.blend_func[0], s.blend_func[1], s.blend_func[2], s.blend_func[3]);
    glBlendEquationSeparate(s.blend_equation[0], s.blend_equation[1]);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(s.color_mask & 1, s.color_mask >> 1 & 1, s.color_mask >> 2 & 1,
                s.color_mask >> 3 & 1);
    for (int i = 0; i < 8; ++i) {
      const auto& a = s.attributes[i];
      if (a.enabled) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, a.size, a.type, a.normalized, a.stride, zeros[a.stream] + a.offset);
      } else {
        glDisableVertexAttribArray(i);
      }
    }
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }

 private:
  GLuint texture_ = 0, fbo_ = 0;
};

// Leaves `program` 0 on failure.
void Build(Job& job) {
  const char* text[2] = {job.vertex.c_str(), job.fragment.c_str()};
  for (int i : {0, 1}) {
    job.shaders[i] = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
    glShaderSource(job.shaders[i], 1, &text[i], nullptr);
    glCompileShader(job.shaders[i]);
  }
  const GLuint program = glCreateProgram();
  glAttachShader(program, job.shaders[0]);
  glAttachShader(program, job.shaders[1]);
  GLuint next = 0;
  for (uint32_t reg = 0; reg < 16; ++reg) {
    if (!(job.entry->mask & (1u << reg))) continue;
    const char name[] = {'v', static_cast<char>(reg < 10 ? '0' + reg : '1'),
                         static_cast<char>(reg < 10 ? 0 : '0' + reg - 10), 0};
    glBindAttribLocation(program, next++, name);
  }
  glLinkProgram(program);
  GLint ok = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (ok) {
    job.program = program;
  } else {
    glDeleteProgram(program);
  }
}

struct Worker {
  EGLDisplay display;
  EGLSurface surface;
  EGLContext context;
  Job* jobs;
  int count;
  int failed = 0;  // jobs, or -1 if the context could not be used
  uint32_t us = 0;
  volatile bool done = false;
};

void Work(Worker& w) {
  if (!eglMakeCurrent(w.display, w.surface, w.surface, w.context)) {
    w.failed = -1;
    return;
  }
  {
    Scene scene;
    glFinish();
    const uint64_t start = PerfNowUs();
    for (int i = 0; i < w.count; ++i) {
      Build(w.jobs[i]);
      if (!w.jobs[i].program) {
        ++w.failed;
        continue;
      }
      scene.Draw(w.jobs[i].program, w.jobs[i].entry->state);
      glFinish();
    }
    w.us = static_cast<uint32_t>(PerfNowUs() - start);
  }
  glFinish();
  eglMakeCurrent(w.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}

TInt WorkerMain(TAny* arg) {
  auto& w = *static_cast<Worker*>(arg);
  Work(w);
  eglReleaseThread();
  w.done = true;
  return KErrNone;
}

struct Rounds {
  std::vector<uint32_t> us;
  void Report(const char* median, const char* p90, const char* worst, const ProbeLog& log) {
    if (us.empty()) return;
    // The library has no ready sort for plain words.
    std::sort(us.begin(), us.end(), [](uint32_t a, uint32_t b) { return a < b; });
    log(median, us[us.size() / 2]);
    log(p90, us[us.size() * 9 / 10]);
    log(worst, us.back());
  }
};

}  // namespace

void ProbeBackgroundCompile(const warmup::Entry* entries, int count, const ProbeLog& log) {
  // Two jobs of the same kind: the first half here, the second in the worker.
  const int half = count / 2;
  if (!half) return;
  std::vector<Job> jobs(2 * half);
  for (int i = 0; i < 2 * half; ++i) {
    // Neighbors in the list are alike, so deal them out in turn.
    const auto& e = entries[i];
    auto& job = jobs[i / 2 + (i & 1) * half];
    job.vertex = e.vertex;
    job.fragment = e.fragment;
    job.entry = &e;
  }
  Worker w;
  w.display = eglGetCurrentDisplay();
  w.jobs = jobs.data() + half;
  w.count = half;
  const EGLContext mine = eglGetCurrentContext();
  EGLint id = 0, found = 0;
  EGLConfig config{};
  eglQueryContext(w.display, mine, EGL_CONFIG_ID, &id);
  const EGLint same[] = {EGL_CONFIG_ID, id, EGL_NONE};
  const EGLint other[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                          EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_NONE};
  const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
  const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  w.surface = EGL_NO_SURFACE;
  w.context = EGL_NO_CONTEXT;
  // The window's config need not take pbuffers.
  for (const EGLint* wanted : {same, other}) {
    if (!eglChooseConfig(w.display, wanted, &config, 1, &found) || !found) continue;
    w.surface = eglCreatePbufferSurface(w.display, config, size);
    if (w.surface == EGL_NO_SURFACE) continue;
    w.context = eglCreateContext(w.display, config, mine, version);
    if (w.context != EGL_NO_CONTEXT) break;
    eglDestroySurface(w.display, w.surface);
    w.surface = EGL_NO_SURFACE;
  }
  if (w.context == EGL_NO_CONTEXT) {
    log("probe: no shared context, EGL error", eglGetError());
    return;
  }
  {
    Scene scene;
    uint64_t start = PerfNowUs();
    for (int i = 0; i < half; ++i) {
      Build(jobs[i]);
      if (!jobs[i].program) continue;
      scene.Draw(jobs[i].program, jobs[i].entry->state);
      glFinish();
    }
    log("probe: us per program here", static_cast<int>((PerfNowUs() - start) / half));
    const auto round = [&](Rounds& rounds) {
      const uint64_t t = PerfNowUs();
      for (int i = 0; i < half; ++i) {
        if (jobs[i].program) scene.Draw(jobs[i].program, jobs[i].entry->state);
      }
      glFinish();
      rounds.us.push_back(static_cast<uint32_t>(PerfNowUs() - t));
    };
    Rounds idle, busy;
    idle.us.reserve(kBaselineRounds);
    busy.us.reserve(kMaxRounds);
    for (int i = 0; i < kBaselineRounds; ++i) round(idle);
    idle.Report("probe: us per round idle, median", "probe: 90%", "probe: worst", log);

    RThread thread;
    const TInt err = thread.Create(_L("compile"), WorkerMain, 0x8000, nullptr, &w);
    if (err) {
      log("probe: no thread", err);
    } else {
      TRequestStatus ended;
      thread.SetPriority(EPriorityLess);  // as it would be during the game
      thread.Logon(ended);
      start = PerfNowUs();
      thread.Resume();
      while (!w.done && ended == KRequestPending) {
        if (busy.us.size() < kMaxRounds) {
          round(busy);
        }
        User::After(2000);  // the game is idle for part of a frame, too
      }
      User::WaitForRequest(ended);
      thread.Close();
      busy.Report("probe: us per round compiling, median", "probe: 90%", "probe: worst", log);
      log("probe: rounds while compiling", static_cast<int>(busy.us.size()));
      log("probe: us per program in the worker", static_cast<int>(w.us / half));
      log("probe: failed in the worker", w.failed);
      uint32_t first = 0, second = 0, drawn = 0;
      for (int i = half; i < 2 * half; ++i) {
        if (!jobs[i].program) continue;
        for (uint32_t* sum : {&first, &second}) {
          start = PerfNowUs();
          scene.Draw(jobs[i].program, jobs[i].entry->state);
          glFinish();
          *sum += static_cast<uint32_t>(PerfNowUs() - start);
        }
        ++drawn;
      }
      if (drawn) {
        log("probe: us to draw the worker's program here", first / drawn);
        log("probe: the same again", second / drawn);
      }
    }
  }
  eglDestroyContext(w.display, w.context);
  eglDestroySurface(w.display, w.surface);
  glUseProgram(0);
  log("probe: memory KB with the programs", -1);
  for (auto& job : jobs) {
    if (job.program) glDeleteProgram(job.program);
    for (GLuint shader : job.shaders) {
      if (shader) glDeleteShader(shader);
    }
  }
  glFinish();
  log("probe: memory KB without them", -1);
  log("probe: GL error", glGetError());
}

}  // namespace ctr::gpu
