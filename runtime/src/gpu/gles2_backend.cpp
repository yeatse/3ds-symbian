// The GPU host thread: owns the window and the GLES2 context, runs queued
// GSP commands in order, shows the top screen scaled to the window with the
// bottom screen as a toggled overlay, and feeds window input to hid:USER.

#include <GLES2/gl2.h>
#include <e32debug.h>
#include <e32std.h>

#include <cstring>
#include <optional>

#include "gpu/gpu.h"
#include "gpu/renderer.h"
#include "host_thread.h"
#include "input.h"
#include "runtime.h"
#include "symbian/api/display/gles_window_context.h"
#include "symbian/api/display/window_surface.h"

namespace oot3d::gpu {

namespace {

namespace display = symbian::api::display;

constexpr uint32_t kQueueSlots = 64;
constexpr int kOverlayKey = 0xA4;  // EStdKeyDevice0, the left soft key
constexpr TInt kPollUs = 4000;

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
bool gPresent = false;
ScreenSource gTop;
ScreenSource gBottom;

void Check(const absl::Status& status, const char* what) {
  if (!status.ok()) {
    RDebug::Printf("OOT3D gpu %s: %.*s", what,
                   static_cast<int>(status.message().size()),
                   status.message().data());
    Fatal(what, static_cast<uint32_t>(status.code()));
  }
}

void Execute(const uint32_t* command) {
  switch (command[0] & 0xFF) {
    case 0:  // RequestDma(src, dst, size)
      if (command[3]) {
        std::memmove(GuestPointer(command[2], command[3]),
                     GuestPointer(command[1], command[3]), command[3]);
      }
      gComplete(kDma);
      return;
    case 1:  // SubmitGpuCommandList(addr, size, ...)
      RunCommandList(command[1], command[2]);
      gComplete(kP3d);
      return;
    case 2:  // MemoryFill: buf0 start/value/end, buf1 start/value/end,
             // control0 | control1 << 16
      if (command[1]) {
        MemoryFill(command[1], command[2], command[3], command[7] & 0xFFFF);
        FillTargets(command[1], command[2], command[3], command[7] & 0xFFFF);
      }
      if (command[4]) {
        MemoryFill(command[4], command[5], command[6], command[7] >> 16);
        FillTargets(command[4], command[5], command[6], command[7] >> 16);
      }
      // With both buffers set only PSC0 is raised.
      if (command[1]) {
        gComplete(kPsc0);
      } else if (command[4]) {
        gComplete(kPsc1);
      }
      return;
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
    RDebug::Printf("OOT3D gpu shader log: %s", log);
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
  Rect top{};
  Rect bottom{};

  void Update(int width, int height) {
    window_w = width;
    window_h = height;
    sideways = height > width;
    view_w = sideways ? height : width;
    view_h = sideways ? width : height;
    top = Fit(kTopColumns, kColumn);
    bottom = Fit(kBottomColumns, kColumn);
  }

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
    if (vx < bottom.x || vy < bottom.y || vx >= bottom.x + bottom.w ||
        vy >= bottom.y + bottom.h) {
      return false;
    }
    *bx = (vx - bottom.x) * static_cast<int>(kBottomColumns) / bottom.w;
    *by = (vy - bottom.y) * static_cast<int>(kColumn) / bottom.h;
    return true;
  }
};

class Presenter {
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
    textures_[0] = NewTexture(kTopColumns);
    textures_[1] = NewTexture(kBottomColumns);
  }

  void Draw(const Layout& layout, const ScreenSource& top, const ScreenSource& bottom,
            bool show_bottom) {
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
    DrawScreen(layout, layout.top, top, 0, kTopColumns);
    if (show_bottom) {
      DrawScreen(layout, layout.bottom, bottom, 1, kBottomColumns);
    }
  }

 private:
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
    if (!DisplayAlias(source.addr, &texture, &flipped)) {
      Upload(source, texture, columns);
    }
    layout.Viewport(rect);
    // Window corners to texel (u: along a column, bottom to top; v: column
    // index). A transfer without the flip flag keeps render order: lines reversed.
    const GLfloat v0 = flipped ? 0 : 1;
    const GLfloat v1 = 1 - v0;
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

  void Upload(const ScreenSource& source, GLuint texture, uint32_t columns) {
    const uint32_t bpp = BytesPerPixel(source.format);
    if (source.stride < kColumn * bpp) {
      Fatal("framebuffer stride too small", source.stride);
    }
    const uint8_t* src = GuestPointer(source.addr, source.stride * columns);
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

bool PopCommand(uint32_t* command) {
  gQueueLock.Wait();
  const bool any = gCount != 0;
  if (any) {
    std::memcpy(command, gQueue[gHead], sizeof(gQueue[0]));
    gHead = (gHead + 1) % kQueueSlots;
    --gCount;
  }
  gQueueLock.Signal();
  return any;
}

bool TakePresent(ScreenSource* top, ScreenSource* bottom) {
  gQueueLock.Wait();
  const bool any = gPresent;
  gPresent = false;
  *top = gTop;
  *bottom = gBottom;
  gQueueLock.Signal();
  return any;
}

TInt GpuThread(TAny*) {
  auto window = display::WindowSurface::CreateUnique(
      "OoT3D", display::WindowSurfaceOptions{.prefer_landscape = true});
  Check(window.status(), "create window");
  auto context = display::GlesWindowContext::CreateUnique(window->get(), 2);
  Check(context.status(), "create GLES2 context");
  Check((*context)->MakeCurrent(), "make context current");
  Check((*context)->SetSwapInterval(0), "set swap interval");
  InitRenderer();
  auto presenter = new Presenter;
  presenter->Init();
  auto size = (*context)->SurfaceSize();
  Check(size.status(), "surface size");
  RDebug::Printf("OOT3D gpu window %dx%d", size->width, size->height);
  Layout layout;
  layout.Update(size->width, size->height);
  bool show_bottom = false;
  bool touching = false;
  gReady.Signal();
  uint32_t command[8];
  for (;;) {
    gWork.Wait(kPollUs);
    while (PopCommand(command)) {
      Execute(command);
    }
    ScreenSource top, bottom;
    if (TakePresent(&top, &bottom)) {
      presenter->Draw(layout, top, bottom, show_bottom);
      Check((*context)->Swap(), "swap");
      EndFrame();
    }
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
          if (in.scan_code == kOverlayKey) {
            if (down && in.repeats == 0) {
              show_bottom = !show_bottom;
            }
          } else {
            input::Key(in.scan_code, down);
          }
          break;
        }
        case display::WindowInputKind::kPointerDown:
        case display::WindowInputKind::kPointerMove: {
          if (in.pointer != 0) {
            break;
          }
          int x, y;
          if (in.kind == display::WindowInputKind::kPointerDown) {
            touching = show_bottom && layout.ToBottom(in.x, in.y, &x, &y);
          } else if (touching && !layout.ToBottom(in.x, in.y, &x, &y)) {
            break;  // keep the last position while the finger strays outside
          }
          if (touching) {
            input::Touch(true, x, y);
          }
          break;
        }
        case display::WindowInputKind::kPointerUp:
          if (in.pointer == 0 && touching) {
            touching = false;
            input::Touch(false, 0, 0);
          }
          break;
        case display::WindowInputKind::kDisplayChanged:
          Check((*context)->RefreshSurface(), "refresh surface");
          size = (*context)->SurfaceSize();
          Check(size.status(), "surface size");
          layout.Update(size->width, size->height);
          RDebug::Printf("OOT3D gpu window %dx%d", size->width, size->height);
          break;
        default:
          break;
      }
    }
  }
}

}  // namespace

void SetCompletion(CompleteFn complete) { gComplete = complete; }

void Start() {
  if (gQueueLock.CreateLocal() != KErrNone || gWork.CreateLocal(0) != KErrNone ||
      gReady.CreateLocal(0) != KErrNone) {
    Fatal("GPU queue", 0);
  }
  StartHostThread(_L("gpu"), GpuThread, nullptr, 0x10000);
  gReady.Wait();
}

void Submit(const uint32_t* command) {
  gQueueLock.Wait();
  if (gCount == kQueueSlots) {
    Fatal("GPU queue full", command[0]);
  }
  std::memcpy(gQueue[(gHead + gCount) % kQueueSlots], command,
              sizeof(gQueue[0]));
  ++gCount;
  gQueueLock.Signal();
  gWork.Signal();
}

void Present(const ScreenSource& top, const ScreenSource& bottom) {
  gQueueLock.Wait();
  gTop = top;
  gBottom = bottom;
  gPresent = true;
  gQueueLock.Signal();
  gWork.Signal();
}

}  // namespace oot3d::gpu
