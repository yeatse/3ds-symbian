#include <cstdio>

#include "gpu/gpu.h"
#include "hle/ipc.h"
#include "hle/memory.h"
#include "hle/y2r.h"
#include "runtime.h"

namespace oot3d {
namespace {

struct Conversion {
  y2r::Plane y{}, u{}, v{}, dst{};
  uint16_t width = 0, height = 0;
  uint8_t input = 0, output = 0, rotation = 0, tiled = 0, coefficient = 0;
};

class Y2r final : public Service {
 public:
  Y2r() : Service("y2r:u"), done_(new KEvent(KEvent::kOneShot)) {
    done_->AddRef();
  }

  ~Y2r() override { done_->Release(); }

  void Handle(uint32_t* cmd) override {
    const auto id = cmd[0] >> 16;
    const auto plane = [&] {
      return y2r::Plane{cmd[1], cmd[2], static_cast<uint16_t>(cmd[3]),
                        static_cast<uint16_t>(cmd[4])};
    };
    switch (cmd[0]) {
      case 0x002B0000:  // DriverInitialize
      case 0x002C0000:  // DriverFinalize
        gpu::SetVideoActive(id == 0x2B);
        ++epoch_;
        config_ = {};
        interrupt_ = false;
        done_->Clear();
        break;
      case 0x00010040:
        config_.input = cmd[1];
        break;
      case 0x00030040:
        config_.output = cmd[1];
        break;
      case 0x00050040:
        config_.rotation = cmd[1];
        break;
      case 0x00070040:
        config_.tiled = cmd[1];
        break;
      case 0x000D0040:
        interrupt_ = (cmd[1] & 0xff) != 0;
        break;
      case 0x000F0000:  // GetTransferEndEvent
        cmd[0] = Header(id, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kCopyHandleDesc;
        cmd[3] = CreateHandle(done_);
        return;
      case 0x00100102:
        config_.y = plane();
        break;
      case 0x00110102:
        config_.u = plane();
        break;
      case 0x00120102:
        config_.v = plane();
        break;
      case 0x00180102:
        config_.dst = plane();
        break;
      case 0x001A0040:
        config_.width = cmd[1];
        break;
      case 0x001C0040:
        config_.height = cmd[1];
        break;
      case 0x00200040:
        config_.coefficient = cmd[1];
        break;
      case 0x00220040:
        break;  // RGB8 has no alpha channel.
      case 0x00260000:
        Start();
        break;
      case 0x00270000:  // StopConversion
        ++epoch_;
        done_->Clear();
        break;
      case 0x00280000:  // IsBusyConversion
        cmd[0] = Header(id, 2, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = busy_;
        return;
      default:
        Unknown(cmd);
    }
    cmd[0] = Header(id, 1, 0);
    cmd[1] = kResultSuccess;
  }

 private:
  void Start() {
    const auto c = config_;
    const unsigned w = c.width, h = c.height;
    if (busy_) {
      Fatal("overlapping Y2R start", epoch_);
    }
    if (c.input != 1 || c.output != 1 || c.rotation || c.tiled != 1 ||
        c.coefficient != 2 || !w || w > 512 || !h || h > 1024 ||
        ((w | h) & 7)) {
      char msg[112];
      std::snprintf(msg, sizeof(msg), "Y2R %ux%u in=%u out=%u rot=%u tile=%u",
                    w, h, c.input, c.output, c.rotation, c.tiled);
      Fatal(msg, c.coefficient);
    }
    const auto check = [](const y2r::Plane& p, unsigned row, unsigned rows,
                          bool output) {
      const auto size = p.Span(row, rows);
      if (!size || !InCommittedHeap(p.addr, size, output)) {
        char msg[112];
        std::snprintf(msg, sizeof(msg),
                      "Y2R %s bytes=%u unit=%u gap=%u need=%ux%u",
                      output ? "dst" : "src", unsigned(p.bytes), p.unit, p.gap,
                      row, rows);
        Fatal(msg, p.addr);
      }
      return size;
    };
    check(c.y, w, h, false);
    check(c.u, w / 2, h / 2, false);
    check(c.v, w / 2, h / 2, false);
    const auto size = check(c.dst, w * 24, h / 8, true);
    const auto epoch = epoch_;
    busy_ = true;
    done_->Clear();
    // Keep the kernel available to audio and VBlank during the pixel loop.
    Unlock();
    y2r::Convert(reinterpret_cast<const uint8_t*>(c.y.addr), c.y.Stride(),
                 reinterpret_cast<const uint8_t*>(c.u.addr), c.u.Stride(),
                 reinterpret_cast<const uint8_t*>(c.v.addr), c.v.Stride(),
                 reinterpret_cast<uint8_t*>(c.dst.addr), c.dst.Stride(), w, h);
    Lock();
    gpu::NotifyFlush(c.dst.addr, size);
    busy_ = false;
    if (interrupt_ && epoch == epoch_) {
      done_->Signal();
    }
  }

  Conversion config_;
  KEvent* done_;
  bool interrupt_ = false, busy_ = false;
  uint32_t epoch_ = 0;
};

}  // namespace

Service* NewY2rService() {
  return new Y2r;
}

}  // namespace oot3d
