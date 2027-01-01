// The GPU host thread: owns the window and the GLES2 context, runs queued
// GSP commands in order, shows the top screen scaled to the window with the
// bottom screen as a toggled overlay, and feeds window input to hid:USER.

#include <atomic>
#include <cstdio>
#include <cstring>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <e32debug.h>
#include <e32keys.h>
#include <e32std.h>
#include <f32file.h>

#include "audio/audio_out.h"
#include "controls.h"
#include "cpu_profile.h"
#include "end_key.h"
#include "game.h"
#include "gpu/dirty_pages.h"
#include "gpu/gpu.h"
#include "gpu/menu_overlay.h"
#include "gpu/pad_overlay.h"
#include "gpu/perf_hud.h"
#include "gpu/perf_stats.h"
#include "gpu/renderer.h"
#include "gpu/stall_trace.h"
#include "gpu/warmup_screen.h"
#include "hle/kernel.h"
#include "host_thread.h"
#include "menu.h"
#include "native_heap.h"
#include "runtime.h"
#include "symbian/api/display/gles_window_context.h"
#include "symbian/api/display/window_surface.h"

namespace ctr::gpu {

namespace {

namespace display = symbian::api::display;

constexpr uint32_t kQueueSlots = 64;
constexpr int kOverlayKey = 0xA4;  // EStdKeyDevice0, the left soft key
constexpr uint64_t kWarmupRedrawUs = 500000;
// Graphics memory the warmup leaves for the game.
constexpr long long kWarmupReserve = 36 << 20;
constexpr TInt kPollUs = 8000;
// Above the phone application's capture of the End key; held only while
// the game is in front.
constexpr int kKeyCapturePriority = 0x7FFFFFFF;

// Phone keys taken from the system while in front (needs SwEvent): End opens
// the menu, the camera key is L. The volume keys stay with the system: the
// 808 turns them into RemCon commands for the audio thread.
struct CapturedKey {
  int scan_code;
  TUint key_code;
  const char* name;
};
constexpr CapturedKey kCapturedKeys[] = {
    {EStdKeyNo, EKeyNo, "end"},
    {EStdKeyDevice7, EKeyDevice7, "camera"},
    {EStdKeyApplication19, EKeyApplication19, "camera focus"},
};
// Deferred swap: swap once no command has arrived for this long.
constexpr TInt kIdleSwapUs = 2000;

enum Interrupt : uint8_t {
  kPsc0 = 0,
  kPsc1 = 1,
  kPpf = 4,
  kP3d = 5,
  kDma = 6,
};

CompleteFn gComplete = nullptr;
RFastLock gQueueLock;
RSemaphore gWork;
RSemaphore gReady;
uint32_t gQueue[kQueueSlots][8];
uint32_t gHead = 0;
uint32_t gCount = 0;
PresentBoundary gPresent;
uint32_t gPresentVBlank = 0, gMerged = 0;
uint64_t gPresentTime = 0;
bool gWorkPending = false;
ScreenSource gTop;
ScreenSource gBottom;
std::atomic<bool> gAborting{false};
uint32_t gFrames = 0;
TInt64 gStartUs = 0;
display::WindowSurface* gWindow = nullptr;
display::GlesWindowContext* gContext = nullptr;

void WriteTextFile(RFs& fs, const TDesC& path, const char* data, size_t len) {
  RFile file;
  if (file.Replace(fs, path, EFileWrite) != KErrNone) {
    return;
  }
  file.Write(TPtrC8(reinterpret_cast<const TUint8*>(data),
                    static_cast<TInt>(len)));
  file.Flush();
  file.Close();
}

// Graphics memory from EGL_NOK_resource_profiling2, in bytes; -1 if absent.
struct GpuMemory {
  long long total = -1, used = -1, mine_private = -1, mine_shared = -1;
};

GpuMemory QueryGpuMemory() {
  GpuMemory m;
  static const auto query = reinterpret_cast<PFNEGLQUERYPROFILINGDATANOKPROC>(
      eglGetProcAddress("eglQueryProfilingDataNOK"));
  const EGLDisplay display = eglGetCurrentDisplay();
  if (!query || display == EGL_NO_DISPLAY) return m;
  EGLint data[128];
  EGLint count = 0;
  if (!query(display, EGL_PROF_QUERY_GLOBAL_BIT_NOK | EGL_PROF_QUERY_MEMORY_USAGE_BIT_NOK,
             data, 128, &count)) {
    return m;
  }
  // Attribute/value pairs; per-process entries follow their process id
  // (two words), and only this process's are kept.
  const TUint64 self = RProcess().Id().Id();
  bool mine = false;
  for (EGLint i = 0; i + 1 < count && i + 1 < 128;) {
    const EGLint key = data[i];
    if (key == EGL_PROF_PROCESS_ID_NOK && i + 2 < count) {
      const TUint64 id = static_cast<TUint32>(data[i + 1]) |
                         (static_cast<TUint64>(static_cast<TUint32>(data[i + 2])) << 32);
      mine = id == self;
      i += 3;
      continue;
    }
    const long long value = data[i + 1];
    if (key == EGL_PROF_TOTAL_MEMORY_NOK) m.total = value;
    if (key == EGL_PROF_USED_MEMORY_NOK) m.used = value;
    if (mine && key == EGL_PROF_PROCESS_USED_PRIVATE_MEMORY_NOK) m.mine_private = value;
    if (mine && key == EGL_PROF_PROCESS_USED_SHARED_MEMORY_NOK) m.mine_shared = value;
    i += 2;
  }
  return m;
}

[[noreturn]] void AbortOnGlError(const char* stage, uint32_t error) {
  gAborting.store(true, std::memory_order_relaxed);
  const GlFailureInfo info = LastGlFailureInfo();
  TTime now;
  now.UniversalTime();
  const TInt64 uptime_us = gStartUs ? (now.Int64() - gStartUs) : 0;
  RHeap& heap = User::Heap();
  TInt heap_largest = 0;
  const TInt heap_avail = heap.Available(heap_largest);
  const TInt heap_size = heap.Size();
  const TInt heap_max = heap.MaxLength();
  const GpuMemory gpu_mem = QueryGpuMemory();

  RDebug::Printf(
      GAME_TAG " FATAL gl %s err=%u (0x%04x) frame=%u draws=%u progs=%u cur=%u "
      "key=%08x%08x c=%u cnt=%u max=%u",
      stage ? stage : "", static_cast<unsigned>(error),
      static_cast<unsigned>(error), static_cast<unsigned>(gFrames),
      static_cast<unsigned>(info.draws), static_cast<unsigned>(info.programs),
      static_cast<unsigned>(info.program_number),
      static_cast<unsigned>(info.program_key >> 32),
      static_cast<unsigned>(info.program_key),
      static_cast<unsigned>(info.c_count), static_cast<unsigned>(info.count),
      static_cast<unsigned>(info.max_index));

  char report[4096];
  int n = std::snprintf(
      report, sizeof(report),
      GAME_TAG " GL_ERROR stage=%s err=%u (0x%04x) version=" GAME_VERSION "\n"
      "uptime_us=%lld frames=%u draws=%u programs=%u targets=%u\n"
      "program=%u key=%08x%08x in=0x%x out=0x%x\n"
      "vs_bytes=%u fs_bytes=%u vs_dyn_reads=%u uniforms c=%u\n"
      "draw indexed=%d expanded_gs=%d topo=%u count=%u max_index=%u\n"
      "target=%ux%u color_fmt=%u depth_fmt=%u\n"
      "heap size=%d max=%d avail=%d largest=%d\n"
      "gpu_mem total=%lld used=%lld mine_private=%lld mine_shared=%lld\n"
      "caches vbo=%u (%u buffers) ebo=%u tex=%u (%u textures)\n"
      "allocations=%u last=%s %ux%u format=%u bytes=%u\n",
      stage ? stage : "", static_cast<unsigned>(error),
      static_cast<unsigned>(error), static_cast<long long>(uptime_us),
      static_cast<unsigned>(gFrames), static_cast<unsigned>(info.draws),
      static_cast<unsigned>(info.programs), static_cast<unsigned>(info.targets),
      static_cast<unsigned>(info.program_number),
      static_cast<unsigned>(info.program_key >> 32),
      static_cast<unsigned>(info.program_key),
      static_cast<unsigned>(info.input_mask),
      static_cast<unsigned>(info.output_mask),
      static_cast<unsigned>(info.vs_bytes),
      static_cast<unsigned>(info.fs_bytes),
      static_cast<unsigned>(info.vs_dyn_reads),
      static_cast<unsigned>(info.c_count), info.indexed ? 1 : 0,
      info.expanded_gs ? 1 : 0, static_cast<unsigned>(info.topology),
      static_cast<unsigned>(info.count), static_cast<unsigned>(info.max_index),
      static_cast<unsigned>(info.target_w),
      static_cast<unsigned>(info.target_h),
      static_cast<unsigned>(info.target_color_fmt),
      static_cast<unsigned>(info.target_depth_fmt),
      static_cast<int>(heap_size), static_cast<int>(heap_max),
      static_cast<int>(heap_avail), static_cast<int>(heap_largest),
      gpu_mem.total, gpu_mem.used, gpu_mem.mine_private, gpu_mem.mine_shared,
      static_cast<unsigned>(info.vertex_bytes),
      static_cast<unsigned>(info.vertex_buffers),
      static_cast<unsigned>(info.index_bytes),
      static_cast<unsigned>(info.texture_bytes),
      static_cast<unsigned>(info.texture_count),
      static_cast<unsigned>(info.allocations), info.alloc_kind ? info.alloc_kind : "none",
      static_cast<unsigned>(info.alloc_width), static_cast<unsigned>(info.alloc_height),
      static_cast<unsigned>(info.alloc_format), static_cast<unsigned>(info.alloc_bytes));
  if (n < 0) {
    n = 0;
  }
  int len = n < static_cast<int>(sizeof(report))
                ? n
                : static_cast<int>(sizeof(report)) - 1;
  if (info.info_log && info.info_log[0] &&
      len < static_cast<int>(sizeof(report)) - 1) {
    const int extra =
        std::snprintf(report + len, sizeof(report) - static_cast<size_t>(len),
                      "info_log=%s\n", info.info_log);
    if (extra > 0) {
      len += (len + extra < static_cast<int>(sizeof(report)))
                 ? extra
                 : static_cast<int>(sizeof(report)) - 1 - len;
    }
  }

  RFs fs;
  if (fs.Connect() == KErrNone) {
    WIDE_LIT(KFatalPath, GAME_DIR, "fatal.txt");
    WriteTextFile(fs, KFatalPath, report, static_cast<size_t>(len));
    if (info.vs_source) {
      WIDE_LIT(KFailVert, GAME_DIR, "fail_gl.vert");
      WriteTextFile(fs, KFailVert, info.vs_source, std::strlen(info.vs_source));
    }
    if (info.fs_source) {
      WIDE_LIT(KFailFrag, GAME_DIR, "fail_gl.frag");
      WriteTextFile(fs, KFailFrag, info.fs_source, std::strlen(info.fs_source));
    }
    fs.Close();
  }

  PerfClose();
  if (gContext) {
    gContext->Close();
  }
  if (gWindow) {
    gWindow->Close();
  }
  RProcess().Kill(KErrGeneral);
  for (;;) {
  }
}

void Check(const absl::Status& status, const char* what) {
  if (!status.ok()) {
    RDebug::Printf(GAME_TAG " gpu %s: %.*s", what,
                   static_cast<int>(status.message().size()),
                   status.message().data());
    Fatal(what, static_cast<uint32_t>(status.code()));
  }
}

// E:\<game>\events.log: End key, focus and close events with their times,
// to learn what the phone does around the End key. Rare, so each line is
// flushed.
int64_t UptimeMs() {
  TTime now;
  now.UniversalTime();
  return (now.Int64() - gStartUs) / 1000;
}

void LogEvent(const char* what, int detail = 0) {
  static RFs fs;
  static RFile file;
  static bool open = false, failed = false;
  if (failed) return;
  if (!open) {
    if (fs.Connect() != KErrNone ||
        file.Replace(fs, WIDE_L(GAME_DIR, "events.log"), EFileWrite) != KErrNone) {
      RDebug::Printf(GAME_TAG " events.log could not be opened");
      failed = true;
      return;
    }
    open = true;
  }
  char line[160];
  const int n = std::snprintf(line, sizeof(line), "%lld ms frame %u %s %d\n",
                              static_cast<long long>(UptimeMs()),
                              static_cast<unsigned>(gFrames), what, detail);
  file.Write(TPtrC8(reinterpret_cast<const TUint8*>(line), n));
  file.Flush();
}

// Focus events and Y2R IPC run on different threads. Serialize the decision
// and the process change under the kernel lock, never the event file I/O.
bool gFocused = false;
bool gVideoActive = false;

struct PriorityUpdate {
  TProcessPriority before, target, actual;
  TInt error;
};

PriorityUpdate ApplyGamePriority(bool focus_event) {
  RProcess self;
  const auto before = self.Priority();
  const auto target = !gFocused      ? EPriorityBackground
                      : gVideoActive ? EPriorityForeground
                                     : EPriorityHigh;
  // Only a focus gain can promote a process already lowered by the window
  // server, even if its focus loss event is still queued.
  const bool change = before != target &&
                      (before == EPriorityHigh || before == EPriorityForeground ||
                       (focus_event && gFocused && before < target));
  const TInt error = change ? self.SetPriority(target) : KErrNone;
  const auto actual = self.Priority();
  if (gVideoActive && actual > EPriorityForeground) {
    Fatal("video process priority", error != KErrNone ? error : int(actual));
  }
  return {before, target, actual, error};
}

void SetGamePriority(bool focused) {
  Lock();
  gFocused = focused;
  const auto [before, target, actual, error] = ApplyGamePriority(true);
  Unlock();
  char line[96];
  std::snprintf(line, sizeof(line), "priority from %d target %d rc %d actual",
                int(before), int(target), int(error));
  LogEvent(line, actual);
  RDebug::Printf(GAME_TAG " %s %d", line, int(actual));
}

void RunCommand(const uint32_t* command, int64_t cpu0) {
  switch (command[0] & 0xFF) {
    case 0:  // RequestDma(src, dst, size)
      if (command[3]) {
        gDirtyPages.Mark(command[2], command[3]);
        std::memmove(GuestPointer(command[2], command[3]),
                     GuestPointer(command[1], command[3]), command[3]);
      }
      gComplete(kDma);
      return;
    case 1:  // SubmitGpuCommandList(addr, size, ...)
      stall::Measure(stall::Kind::List, 0, cpu0,
                     [&] { RunCommandList(command[1], command[2]); });
      gComplete(kP3d);
      return;
    case 2: {  // MemoryFill: buf0 start/value/end, buf1 start/value/end,
               // control0 | control1 << 16
      bool hit0 = false;
      bool hit1 = false;
      FillTargetsPair(command[1], command[2], command[3], command[7] & 0xFFFF,
                      command[4], command[5], command[6], command[7] >> 16,
                      &hit0, &hit1);
      if (command[1] && !hit0) {
        MemoryFill(command[1], command[2], command[3], command[7] & 0xFFFF);
      }
      if (command[4] && !hit1) {
        MemoryFill(command[4], command[5], command[6], command[7] >> 16);
      }
      // With both buffers set only PSC0 is raised.
      if (command[1]) {
        gComplete(kPsc0);
      } else if (command[4]) {
        gComplete(kPsc1);
      }
      return;
    }
    case 3:
      if (!TransferFromTarget(command)) {
        DisplayTransfer(command);
      }
      gComplete(kPpf);
      return;
    case 4:
      TextureCopy(command);
      gComplete(kPpf);
      return;
    default:
      Fatal("unknown GSP command", command[0]);
  }
}

void Execute(const uint32_t* command) {
  const bool detailed = PerfDetailed();
  const uint64_t start = detailed ? PerfNowUs() : 0;
  const bool list = (command[0] & 0xFF) == 1;
  const int64_t cpu0 = detailed && list ? ThreadCpuUs() : -1;
  RunCommand(command, cpu0);
  if (!detailed) {
    return;
  }
  auto& acc = PerfAccum();
  if (list) {
    ++acc.cmd_lists;
    acc.cmd_us += PerfNowUs() - start;
    const int64_t cpu1 = cpu0 >= 0 ? ThreadCpuUs() : -1;
    if (cpu0 >= 0 && cpu1 >= cpu0) {
      acc.cmd_cpu_us += cpu1 - cpu0;
    }
  } else {
    acc.other_gsp_us += PerfNowUs() - start;
  }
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

GLuint Compile(GLenum type, const char* source) {
  const GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512];
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    RDebug::Printf(GAME_TAG " gpu shader log: %s", log);
    Fatal("compile present shader", type);
  }
  return shader;
}

// Both LCD framebuffers hold columns of 240 pixels, each bottom to top: 400
// columns for the top screen, 320 for the bottom one.
constexpr uint32_t kColumn = 240;
constexpr uint32_t kTopColumns = 400;
constexpr uint32_t kBottomColumns = 320;

struct Rect {
  int x, y, w, h;
};

// The window as the player sees it: always landscape. A portrait window is
// read with the device held sideways, its top to the left.
struct Layout {
  int window_w = 0;
  int window_h = 0;
  bool sideways = false;
  int view_w = 0;
  int view_h = 0;
  Rect top{};  // the top screen alone, fitted to the view
  Rect top_stacked{};  // both, top above bottom, centered together
  Rect bottom_stacked{};
  input::ScreenLayout mode = input::ScreenLayout::Top;

  void Update(int width, int height) {
    window_w = width;
    window_h = height;
    sideways = height > width;
    view_w = sideways ? height : width;
    view_h = sideways ? width : height;
    top = Fit(kTopColumns, kColumn);
    // 400 x 480 of 3DS pixels scaled to the view height (or width).
    int unit = view_h;  // pixels per 480 3DS lines
    if (unit * 400 > view_w * 480) unit = view_w * 480 / 400;
    const int top_w = 400 * unit / 480, bottom_w = 320 * unit / 480, h = unit / 2;
    const int y0 = (view_h - 2 * h) / 2;
    top_stacked = {(view_w - top_w) / 2, y0, top_w, h};
    bottom_stacked = {(view_w - bottom_w) / 2, y0 + h, bottom_w, h};
  }

  const Rect& TopRect() const {
    return mode == input::ScreenLayout::Stacked ? top_stacked : top;
  }
  const Rect& BottomRect() const { return bottom_stacked; }

  Rect Fit(int w, int h) const {
    int fw = view_w;
    int fh = view_w * h / w;
    if (fh > view_h) {
      fh = view_h;
      fw = view_h * w / h;
    }
    return {(view_w - fw) / 2, (view_h - fh) / 2, fw, fh};
  }

  void Viewport(const Rect& r) const {
    if (sideways) {
      glViewport(view_h - r.y - r.h, view_w - r.x - r.w, r.h, r.w);
    } else {
      glViewport(r.x, view_h - r.y - r.h, r.w, r.h);
    }
  }

  // Window pixel to bottom-screen pixel; false outside the bottom screen.
  bool ToBottom(int x, int y, int* bx, int* by) const {
    const int vx = sideways ? y : x;
    const int vy = sideways ? view_h - 1 - x : y;
    const Rect& b = BottomRect();
    if (mode == input::ScreenLayout::Top || vx < b.x || vy < b.y || vx >= b.x + b.w ||
        vy >= b.y + b.h) {
      return false;
    }
    *bx = (vx - b.x) * static_cast<int>(kBottomColumns) / b.w;
    *by = (vy - b.y) * static_cast<int>(kColumn) / b.h;
    return true;
  }
};

class Presenter : public OnNativeHeap {
 public:
  void Init() {
    program_ = glCreateProgram();
    glAttachShader(program_, Compile(GL_VERTEX_SHADER, kVertex));
    glAttachShader(program_, Compile(GL_FRAGMENT_SHADER, kFragment));
    glBindAttribLocation(program_, 0, "a_pos");
    glBindAttribLocation(program_, 1, "a_uv");
    glLinkProgram(program_);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
      Fatal("link present program", 0);
    }
    glUseProgram(program_);
    glUniform1i(glGetUniformLocation(program_, "u_tex"), 0);
    pad_.Init(pixels_);
  }

  void SetHudLines(const char* line1, const char* line2) {
    std::snprintf(hud_line1_, sizeof(hud_line1_), "%s", line1 ? line1 : "");
    std::snprintf(hud_line2_, sizeof(hud_line2_), "%s", line2 ? line2 : "");
  }

  void Draw(const Layout& layout, const menu::Menu& menu, const ScreenSource& top,
            const ScreenSource& bottom, const input::Controls& controls) {
    Begin(layout);
    DrawScreen(layout, layout.TopRect(), top, 0, kTopColumns);
    if (controls.ShowsBottom()) {
      DrawScreen(layout, layout.BottomRect(), bottom, 1, kBottomColumns);
    }
    glViewport(0, 0, layout.window_w, layout.window_h);
    pad_.Draw(controls, layout.sideways);
    // The menu can switch the HUD on long after startup.
    const bool hud = PerfHudMode() > 0;
    if (hud && !hud_shown_) {
      if (!hud_ready_) hud_.Init(pixels_);
      hud_ready_ = true;
      hud_line1_[0] = hud_line2_[0] = '\0';
    }
    hud_shown_ = hud;
    if (hud) {
      hud_.Draw(hud_line1_, hud_line2_, layout.sideways);
    }
    menu_.Draw(menu, layout.sideways);
    InvalidateGlState();
  }

  void DrawWarmup(const Layout& layout, WarmupScreen& screen, unsigned done,
                  unsigned total) {
    Begin(layout);
    screen.Draw(done, total, layout.sideways);
    InvalidateGlState();
  }

 private:
  // Clears the window and binds the program and its two vertex arrays.
  void Begin(const Layout& layout) {
    PrepareClientArrays();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, layout.window_w, layout.window_h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(program_);
    glActiveTexture(GL_TEXTURE0);
    for (int i = 2; i < MaxVertexAttribs(); ++i) {
      glDisableVertexAttribArray(i);
    }
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
  }

  PadOverlay pad_;
  MenuOverlay menu_;
  PerfHud hud_;
  bool hud_ready_ = false;
  bool hud_shown_ = false;
  char hud_line1_[64]{};
  char hud_line2_[64]{};
  static GLuint NewTexture(uint32_t columns) {
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, kColumn, columns, 0, GL_RGB,
                 GL_UNSIGNED_SHORT_5_6_5, nullptr);
    return texture;
  }

  void DrawScreen(const Layout& layout, const Rect& rect, const ScreenSource& source,
                  int slot, uint32_t columns) {
    if (!source.addr) {
      return;
    }
    GLuint texture = textures_[slot];
    bool flipped = true;
    float low = 0, high = 1;
    if (!DisplayAlias(source.addr, &texture, &flipped, &low, &high)) {
      if (!Upload(source, textures_[slot], columns, slot == 0)) {
        return;
      }
      texture = textures_[slot];
    }
    layout.Viewport(rect);
    // Window corners to texel (u: along a column, bottom to top; v: column
    // index). A transfer without the flip flag keeps render order: lines reversed.
    const GLfloat v0 = flipped ? low : high;
    const GLfloat v1 = flipped ? high : low;
    const GLfloat upright[] = {
        -1, 1,  1, v0,  // top left
        1,  1,  1, v1,  // top right
        -1, -1, 0, v0,  // bottom left
        1,  -1, 0, v1,  // bottom right
    };
    const GLfloat turned[] = {
        -1, 1,  0, v0,  // screen bottom left
        1,  1,  1, v0,  // screen top left
        -1, -1, 0, v1,  // screen bottom right
        1,  -1, 1, v1,  // screen top right
    };
    const GLfloat* quad = layout.sideways ? turned : upright;
    glBindTexture(GL_TEXTURE_2D, texture);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, quad);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, quad + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }

  bool Upload(const ScreenSource& source, GLuint& texture, uint32_t columns,
              bool top) {
    const uint32_t bpp = BytesPerPixel(source.format);
    if (source.stride < kColumn * bpp) {
      Fatal("framebuffer stride too small", source.stride);
    }
    const uint32_t length = source.stride * columns;
    const uint8_t* src = GuestPointer(source.addr, length);
    if (!texture) {
      // The top viewport is already clear. The bottom overlays live content.
      if (top && source.format == kRgb8 && source.stride == kColumn * 3 &&
          src[0] == 0 && std::memcmp(src, src + 1, length - 1) == 0) {
        return false;
      }
      texture = NewTexture(columns);
    }
    for (uint32_t col = 0; col < columns; ++col) {
      const uint8_t* s = src + col * source.stride;
      uint16_t* d = pixels_ + col * kColumn;
      for (uint32_t i = 0; i < kColumn; ++i, s += bpp) {
        d[i] = ToRgb565(source.format, s);
      }
    }
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kColumn, columns, GL_RGB,
                    GL_UNSIGNED_SHORT_5_6_5, pixels_);
    return true;
  }

  static uint16_t ToRgb565(uint32_t format, const uint8_t* p) {
    uint32_t r, g, b;
    switch (format) {
      case kRgba8:
        r = p[3], g = p[2], b = p[1];
        break;
      case kRgb8:
        r = p[2], g = p[1], b = p[0];
        break;
      case kRgb565:
        return static_cast<uint16_t>(p[0] | p[1] << 8);
      case kRgb5a1: {
        const uint32_t v = p[0] | p[1] << 8;
        return static_cast<uint16_t>((v & 0xFFC0) | (v >> 1 & 0x1F));
      }
      case kRgba4: {
        const uint32_t v = p[0] | p[1] << 8;
        r = (v >> 12) * 17, g = (v >> 8 & 15) * 17, b = (v >> 4 & 15) * 17;
        break;
      }
      default:
        Fatal("unknown framebuffer format", format);
    }
    return static_cast<uint16_t>((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
  }

  GLuint program_ = 0;
  GLuint textures_[2] = {};  // software uploads of the top and bottom screens
  uint16_t pixels_[kColumn * kTopColumns];
};

struct FlushRange {
  uint32_t addr, size;
};
FlushRange gFlushes[64];
uint32_t gFlushCount = 0;

bool PopCommand(uint32_t* command) {
  gQueueLock.Wait();
  const bool any = gPresent.Pop(gCount);
  if (any) {
    for (uint32_t i = 0; i < gFlushCount; ++i) {
      gDirtyPages.MarkFlush(gFlushes[i].addr, gFlushes[i].size);
    }
    gFlushCount = 0;
    std::memcpy(command, gQueue[gHead], sizeof(gQueue[0]));
    gHead = (gHead + 1) % kQueueSlots;
    --gCount;
  }
  gQueueLock.Signal();
  return any;
}

bool TakePresent(ScreenSource* top, ScreenSource* bottom) {
  gQueueLock.Wait();
  if (!gPresent.Take()) {
    gQueueLock.Signal();
    return false;
  }
  if (PerfDetailed()) {
    auto& acc = PerfAccum();
    if (gCount) ++acc.presents_with_backlog;
    static uint32_t previous = 0;
    const uint32_t gap = gPresentVBlank - previous;
    previous = gPresentVBlank;
    if (gFrames && gap) {
      ++(gap == 1 ? acc.vb_gap1 : gap == 2 ? acc.vb_gap2 : gap == 3 ? acc.vb_gap3
                                                                   : acc.vb_gap4plus);
    }
    acc.merged_presents += gMerged;
    gMerged = 0;
    acc.present_queue_us += PerfNowUs() - gPresentTime;
  }
  *top = gTop;
  *bottom = gBottom;
  // This wake may have covered both the present and the next batch.
  const bool wake = gCount && !gWorkPending;
  if (wake) gWorkPending = true;
  gQueueLock.Signal();
  if (wake) {
    gWork.Signal();
  }
  return true;
}

TInt GpuThread(TAny*) {
  TTime start;
  start.UniversalTime();
  gStartUs = start.Int64();
  auto window = display::WindowSurface::CreateUnique(
      GAME_TAG, display::WindowSurfaceOptions{.multi_touch = true,
                                             .prefer_landscape = true});
  Check(window.status(), "create window");
  SetGamePriority(true);
  auto context = display::GlesWindowContext::CreateUnique(window->get(), 2);
  Check(context.status(), "create GLES2 context");
  gWindow = window->get();
  gContext = context->get();
  Check((*context)->MakeCurrent(), "make context current");
  Check((*context)->SetSwapInterval(0), "set swap interval");
  InitRenderer();
  SetGlAbortHandler(AbortOnGlError);
  auto presenter = new Presenter;
  presenter->Init();
  auto size = (*context)->SurfaceSize();
  Check(size.status(), "surface size");
  RDebug::Printf(GAME_TAG " gpu window %dx%d", size->width, size->height);
  Layout layout;
  layout.Update(size->width, size->height);
  input::Controls controls;
  menu::Menu menu;
  input::EndKeyPolicy end_key;
  // Held only while in front: a captured key arrives even in the
  // background, and the phone application needs the End key in a call.
  bool keys_captured = false;
  auto capture_keys = [&](bool capture) {
    if (!capture) {
      if (keys_captured) (*window)->ReleaseCapturedKeys();
      keys_captured = false;
      return;
    }
    if (keys_captured) return;
    keys_captured = true;
    for (const CapturedKey& key : kCapturedKeys) {
      const absl::Status captured =
          (*window)->CaptureKey(key.scan_code, key.key_code, kKeyCapturePriority);
      if (!captured.ok()) {
        RDebug::Printf(GAME_TAG " %s key capture: %.*s", key.name,
                       static_cast<int>(captured.message().size()), captured.message().data());
        char what[48];
        std::snprintf(what, sizeof(what), "%s capture refused", key.name);
        LogEvent(what, static_cast<int>(captured.code()));
      }
    }
    LogEvent("keys captured");
  };
  capture_keys(true);
  // perf_log's mode from the config file, or 1, for switching it back on.
  const int perf_log_mode = PerfLogMode() ? PerfLogMode() : 1;
  bool call_held = false;
  auto open_menu = [&] {
    controls.Cancel();
    input::ReleaseKeys();
    menu.Open({PerfHudMode(), PerfLogMode() > 0, profile::Running()});
  };
  auto end_signal = [&] {
    if (!end_key.Signal(UptimeMs())) return;
    if (menu.IsOpen()) {
      menu.Close();
    } else {
      open_menu();
    }
  };
  auto quit = [&] {
    gAborting.store(true, std::memory_order_relaxed);
    PerfClose();
    SaveProgramWarmup();
    if (gContext) {
      gContext->Close();
    }
    if (gWindow) {
      gWindow->Close();
    }
    RProcess().Kill(KErrNone);
  };
  auto apply_menu = [&](menu::Action action) {
    if (action == menu::Action::Quit) {
      LogEvent("menu quit");
      quit();
    }
    if (action != menu::Action::Changed) return;
    const menu::Settings& s = menu.settings();
    SetPerfModes(s.show_fps, s.perf_log ? perf_log_mode : 0);
    if (s.cpu_profile && !profile::Running()) profile::Start(0);
    if (!s.cpu_profile && profile::Running()) profile::Stop();
    LogEvent("menu settings", s.show_fps | (s.perf_log ? 4 : 0) | (s.cpu_profile ? 8 : 0));
  };
  gBottomVisible = controls.ShowsBottom();
  presenter->Draw(layout, menu, {}, {}, controls);
  Check((*context)->Swap(), "startup swap");
  {
    WarmupScreen screen;
    uint64_t shown = 0;
    const ProgramLists lists = PrewarmPrograms([&](unsigned done, unsigned total) {
      if (done % 32 == 0) {
        const GpuMemory memory = QueryGpuMemory();
        if (memory.total > 0 && memory.total - memory.used < kWarmupReserve) return false;
      }
      const uint64_t now = PerfNowUs();
      if (done && done < total && now - shown < kWarmupRedrawUs) return true;
      shown = now;
      User::ResetInactivityTime();
      presenter->DrawWarmup(layout, screen, done, total);
      Check((*context)->Swap(), "warmup swap");
      return true;
    });
    if (lists.stages) LogEvent("stages not found", lists.stages);
    LogEvent("shipped programs", lists.shipped);
    LogEvent("learned programs", lists.learned);
    LogEvent("known program keys", lists.keys);
  }
  LogEvent("programs prewarmed", gPerfGauges.prewarmed);
  {
    const GpuMemory memory = QueryGpuMemory();
    LogEvent("graphics memory KB", static_cast<int>(memory.total >> 10));
    LogEvent("graphics memory used KB", static_cast<int>(memory.used >> 10));
  }
  PerfInitOnGpuThread();
  gReady.Signal();
  uint32_t command[8];
  char hud_line1[64]{};
  char hud_line2[64]{};
  // Compose at the present request and swap once idle, so the next frame's
  // lists need not queue behind a blocking eglSwapBuffers.
  bool swap_pending = false;
  // Transfers shown by the last present, and whether that was not composed.
  uint32_t last_shown[2] = {};
  bool skipped = false;
  auto swap = [&] {
    const bool timed = PerfDetailed();
    const uint64_t start = timed ? PerfNowUs() : 0;
    Check((*context)->Swap(), "swap");
    if (timed) {
      const uint64_t us = PerfNowUs() - start;
      PerfAccum().swap_us += us;
      PerfAccum().swap_long += us >= 5000;
    }
    swap_pending = false;
  };
  auto wait = [&](TInt timeout) {
    const bool timed = PerfDetailed();
    const uint64_t start = timed ? PerfNowUs() : 0;
    const TInt err = gWork.Wait(timeout);
    if (timed) PerfAccum().wait_us += PerfNowUs() - start;
    return err;
  };
  for (;;) {
    const bool detailed = PerfDetailed();
    const StageStep stage = PrepareStage();
    if (stage.entered) LogEvent("stage entered, programs to link", stage.programs);
    if (stage.done) LogEvent("stage programs linked, ms", stage.ms);
    if (stage.busy) {
      if (swap_pending) swap();
    } else if (!swap_pending) {
      wait(kPollUs);
    } else if (wait(kIdleSwapUs) == KErrTimedOut) {
      swap();
      wait(kPollUs);
    }
    gQueueLock.Wait();
    gWorkPending = false;
    gQueueLock.Signal();
    // Poll window events even when the guest keeps submitting commands.
    unsigned batch = 0;
    while (batch < 32 && PopCommand(command)) {
      ++batch;
      Execute(command);
    }
    ScreenSource top, bottom;
    if (batch < 32 && TakePresent(&top, &bottom)) {
      // The game shows most pictures twice in a row. Composing one again only
      // costs time, but never skip two: the overlays need drawing too.
      const uint32_t shown[] = {DisplaySerial(top.addr),
                                controls.ShowsBottom() ? DisplaySerial(bottom.addr) : ~0u};
      const bool repeat = !skipped && shown[0] && shown[1] && shown[0] == last_shown[0] &&
                          shown[1] == last_shown[1];
      skipped = repeat;
      last_shown[0] = shown[0];
      last_shown[1] = shown[1];
      if (repeat) {
        if (detailed) ++PerfAccum().repeats;
        EndFrame();
        continue;
      }
      if (swap_pending) {
        swap();
      }
      const uint64_t pres_t0 = detailed ? PerfNowUs() : 0;
      presenter->Draw(layout, menu, top, bottom, controls);
      if (detailed) PerfAccum().present_us += PerfNowUs() - pres_t0;
      swap_pending = true;
      ++gFrames;
      if (gCollectPrograms && (gFrames & 63u) == 0) SaveProgramWarmup();
      EndFrame();
      if (PerfEnabled()) {
        PerfOnFrameEnd(hud_line1, sizeof(hud_line1), hud_line2,
                       sizeof(hud_line2));
        if (PerfHudMode() > 0 && (hud_line1[0] || hud_line2[0])) {
          presenter->SetHudLines(hud_line1, hud_line2);
        }
      }
    }
    if (batch == 32) {
      bool wake = false;
      gQueueLock.Wait();
      if ((gCount != 0 || gPresent.pending) && !gWorkPending) {
        gWorkPending = true;
        wake = true;
      }
      gQueueLock.Signal();
      if (wake) {
        gWork.Signal();
      }
    }
    const auto prev_layout = controls.Layout();
    const uint64_t poll_t0 = detailed ? PerfNowUs() : 0;
    for (;;) {
      auto polled = (*window)->PollInput();
      Check(polled.status(), "poll input");
      if (!*polled) {
        break;
      }
      const display::WindowInput& in = **polled;
      switch (in.kind) {
        case display::WindowInputKind::kKeyDown:
        case display::WindowInputKind::kKeyUp: {
          const bool down = in.kind == display::WindowInputKind::kKeyDown;
          const input::HardKey hard =
              in.scan_code == EStdKeyDevice7         ? input::HardKey::kCameraShutter
              : in.scan_code == EStdKeyApplication19 ? input::HardKey::kCameraFocus
                                                     : input::HardKey::kCount;
          if (in.scan_code == EStdKeyIncVolume || in.scan_code == EStdKeyDecVolume) {
            if (down) audio::VolumeKey(in.scan_code == EStdKeyIncVolume ? 1 : -1);
          } else if (hard != input::HardKey::kCount) {
            if (!in.repeats) LogEvent(down ? "hard key down" : "hard key up", in.scan_code);
            if (!menu.IsOpen()) input::SetHardKey(hard, down);
          } else if (in.scan_code == EStdKeyNo) {
            LogEvent(down ? "end down" : "end up", in.repeats);
            if (down && in.repeats == 0) end_signal();
          } else if (menu.IsOpen()) {
            if (down) apply_menu(menu.Key(in.scan_code));
          } else if (in.scan_code == EStdKeyYes) {
            if (down && !call_held && !in.repeats) controls.NextLayout();
            call_held = down;
          } else if (in.scan_code == kOverlayKey) {
            if (down && in.repeats == 0) {
              controls.NextLayout();
            }
          } else {
            input::Key(in.scan_code, down);
          }
          break;
        }
        case display::WindowInputKind::kPointerDown:
        case display::WindowInputKind::kPointerMove:
        case display::WindowInputKind::kPointerUp: {
          const int x = layout.sideways ? in.y : in.x;
          const int y = layout.sideways ? layout.view_h - 1 - in.x : in.y;
          const auto action = in.kind == display::WindowInputKind::kPointerDown
                                  ? input::Action::Down
                              : in.kind == display::WindowInputKind::kPointerUp
                                  ? input::Action::Up
                                  : input::Action::Move;
          if (menu.IsOpen()) {
            if (action == input::Action::Down) {
              apply_menu(menu.Tap(x * 640 / layout.view_w, y * 360 / layout.view_h));
            }
            break;
          }
          int bx = 0, by = 0;
          const bool on_lcd = layout.ToBottom(in.x, in.y, &bx, &by);
          controls.Pointer(action, in.pointer, x * 640 / layout.view_w,
                           y * 360 / layout.view_h, on_lcd, bx, by);
          break;
        }
        case display::WindowInputKind::kCloseRequested:
          RDebug::Printf(GAME_TAG " window close requested");
          LogEvent("close requested");
          quit();
          return KErrNone;
        case display::WindowInputKind::kEndKeyClose:
          LogEvent("end close request");
          end_signal();
          break;
        case display::WindowInputKind::kFocusGained:
          LogEvent("focus gained");
          SetGamePriority(true);
          capture_keys(true);
          audio::VolumeFocus(true);
          gPerfGauges.unfocused = 0;
          break;
        case display::WindowInputKind::kFocusLost:
          LogEvent("focus lost");
          SaveProgramWarmup();  // the task switcher may kill the game
          SetGamePriority(false);
          capture_keys(false);
          audio::VolumeFocus(false);
          call_held = false;
          controls.Cancel();
          input::ReleaseKeys();
          gPerfGauges.unfocused = 1;
          if (PerfEnabled()) ++PerfAccum().focus_lost_n;
          break;
        case display::WindowInputKind::kDisplayChanged:
          call_held = false;
          controls.Cancel();
          input::ReleaseKeys();
          Check((*context)->RefreshSurface(), "refresh surface");
          size = (*context)->SurfaceSize();
          Check(size.status(), "surface size");
          layout.Update(size->width, size->height);
          RDebug::Printf(GAME_TAG " gpu window %dx%d", size->width, size->height);
          break;
        default:
          break;
      }
    }
    if (detailed) PerfAccum().poll_us += PerfNowUs() - poll_t0;
    if (controls.Layout() != prev_layout) {
      layout.mode = controls.Layout();
      gBottomVisible = controls.ShowsBottom();
    }
  }
}

}  // namespace

void SetCompletion(CompleteFn complete) { gComplete = complete; }

void SetVideoActive(bool active) {
  if (gVideoActive == active) {
    return;
  }
  gVideoActive = active;
  const auto [before, target, actual, error] = ApplyGamePriority(false);
  RDebug::Printf(GAME_TAG " Y2R priority from %d target %d rc %d actual %d",
                 int(before), int(target), int(error), int(actual));
}

void Start() {
  if (gQueueLock.CreateLocal() != KErrNone || gWork.CreateLocal(0) != KErrNone ||
      gReady.CreateLocal(0) != KErrNone) {
    Fatal("GPU queue", 0);
  }
  StartHostThread(_L("gpu"), GpuThread, nullptr, 0x10000, EPriorityNormal);
}

void WaitReady() {
  gReady.Wait();
}

void NotifyFlush(uint32_t addr, uint32_t size) {
  if (!size) return;
  gQueueLock.Wait();
  if (gFlushCount == 64) {
    gFlushCount = 1;
    gFlushes[0] = {0, ~0u};
  } else {
    gFlushes[gFlushCount++] = {addr, size};
  }
  gQueueLock.Signal();
}

void Submit(const uint32_t* command) {
  if (gAborting.load(std::memory_order_relaxed)) {
    return;
  }
  gQueueLock.Wait();
  if (gCount == kQueueSlots) {
    Fatal("GPU queue full", command[0]);
  }
  const uint32_t slot = (gHead + gCount) % kQueueSlots;
  std::memcpy(gQueue[slot], command, sizeof(gQueue[0]));
  ++gCount;
  const bool wake = !gWorkPending;
  gWorkPending = true;
  gQueueLock.Signal();
  if (wake) {
    gWork.Signal();
  }
}

void Present(const ScreenSource& top, const ScreenSource& bottom,
             uint32_t vblank) {
  if (gAborting.load(std::memory_order_relaxed)) {
    return;
  }
  gQueueLock.Wait();
  gPresentVBlank = vblank;
  if (PerfDetailed()) {
    gPresentTime = PerfNowUs();
    if (gPresent.pending) ++gMerged;
  }
  gTop = top;
  gBottom = bottom;
  gPresent.Request(gCount);
  const bool wake = !gWorkPending;
  gWorkPending = true;
  gQueueLock.Signal();
  if (wake) {
    gWork.Signal();
  }
}

}  // namespace ctr::gpu
