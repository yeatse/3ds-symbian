// mic:u. A silent microphone: sampling fills the shared buffer with silence
// once and never signals that the buffer is full.

#include <e32debug.h>

#include "game.h"
#include "hle/ipc.h"
#include "runtime.h"

namespace ctr {

namespace {

class Mic : public Service {
 public:
  Mic() : Service("mic:u") {
    buffer_full_ = new KEvent(KEvent::kOneShot);
    buffer_full_->AddRef();
  }

  void Handle(uint32_t* cmd) override {
    const uint32_t id = cmd[0] >> 16;
    switch (id) {
      case 0x0001: {  // MapSharedMem(size, desc, handle)
        auto* block = Get<KMemoryBlock>(cmd[3], KType::kMemoryBlock);
        if (!block || !block->host || cmd[1] < 4 || cmd[1] > block->size) {
          Fatal("mic shared memory", cmd[1]);
        }
        block->AddRef();
        if (block_) {
          block_->Release();
        }
        block_ = block;
        size_ = cmd[1];
        break;
      }
      case 0x0002:  // UnmapSharedMem
        if (block_) {
          block_->Release();
        }
        block_ = nullptr;
        sampling_ = false;
        break;
      case 0x0003:  // StartSampling(encoding, rate, offset, size, loop)
        StartSampling(cmd[1], cmd[3], cmd[4]);
        break;
      case 0x0005:  // StopSampling
        sampling_ = false;
        break;
      case 0x0006:  // IsSampling
        Value(cmd, sampling_);
        return;
      case 0x0007:  // GetBufferFullEvent
        cmd[0] = Header(id, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = kCopyHandleDesc;
        cmd[3] = CreateHandle(buffer_full_);
        return;
      case 0x0008:  // SetGain(gain)
        gain_ = cmd[1] & 0xFF;
        break;
      case 0x0009:  // GetGain
        Value(cmd, gain_);
        return;
      case 0x000A:  // SetPower(on)
        power_ = cmd[1] & 0xFF;
        break;
      case 0x000B:  // GetPower
        Value(cmd, power_);
        return;
      case 0x000C: {  // SetIirFilter(size, mapped buffer)
        const uint32_t descriptor = cmd[2], address = cmd[3];
        cmd[0] = Header(id, 1, 2);
        cmd[1] = kResultSuccess;
        cmd[2] = descriptor;
        cmd[3] = address;
        return;
      }
      case 0x000D:  // SetClamp(on)
        clamp_ = cmd[1] & 0xFF;
        break;
      case 0x000E:  // GetClamp
        Value(cmd, clamp_);
        return;
      default:
        Unknown(cmd);
    }
    cmd[0] = Header(id, 1, 0);
    cmd[1] = kResultSuccess;
  }

 private:
  static void Value(uint32_t* cmd, uint32_t value) {
    cmd[0] = Header(cmd[0] >> 16, 2, 0);
    cmd[1] = kResultSuccess;
    cmd[2] = value;
  }

  void StartSampling(uint32_t encoding, uint32_t offset, uint32_t size) {
    encoding &= 0xFF;
    RDebug::Printf(GAME_TAG " mic StartSampling encoding=%u offset=0x%x size=0x%x",
                   encoding, offset, size);
    // The last word of the block holds the write position.
    if (!block_ || encoding > 3 || offset > size_ - 4 ||
        size > size_ - 4 - offset) {
      Fatal("mic StartSampling", encoding);
    }
    // PCM8, PCM16, signed PCM8, signed PCM16.
    uint8_t* samples = block_->host + offset;
    for (uint32_t i = 0; i < size; ++i) {
      samples[i] = encoding == 0 || (encoding == 1 && (i & 1)) ? 0x80 : 0;
    }
    Mem::Copy(block_->host + size_ - 4, &offset, 4);
    sampling_ = true;
  }

  KEvent* buffer_full_;
  KMemoryBlock* block_ = nullptr;
  uint32_t size_ = 0;
  uint32_t gain_ = 0;
  uint32_t power_ = 0;
  uint32_t clamp_ = 0;
  bool sampling_ = false;
};

}  // namespace

Service* NewMicService() { return new Mic; }

}  // namespace ctr
