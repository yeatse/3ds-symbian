// cfg:u. Configuration blocks for a Chinese-region original 3DS; values
// follow Citra/Azahar defaults except language, region and country.

#include <e32debug.h>

#include "game.h"
#include "hle/ipc.h"
#include "runtime.h"

namespace ctr {

namespace {

constexpr uint32_t kRegionChina = 4;
constexpr uint32_t kModelCtr = 0;  // original 3DS
constexpr uint8_t kLanguageSimplifiedChinese = 6;
constexpr uint8_t kCountryChina = 160;
constexpr uint8_t kSoundStereo = 1;

const uint8_t kLanguage[] = {kLanguageSimplifiedChinese};
const uint8_t kCountryInfo[] = {0, 0, 1, kCountryChina};
const uint8_t kSoundOutput[] = {kSoundStereo};
const uint8_t kUserTimeOffset[8] = {};
const float kStereoCamera[] = {62.0f, 289.0f, 76.80000305f, 46.08000183f,
                               10.0f, 5.0f,   55.58000183f, 21.56999969f};
const uint16_t kUsername[0x1C / 2] = {'L', 'i', 'n', 'k'};
const uint8_t kBirthday[] = {3, 25};  // month, day
const uint8_t kEulaVersion[] = {0x7F, 0x7F, 0, 0};
const uint8_t kRestrictedPhotoExchange[0xC0] = {};

struct Block {
  uint32_t id;
  const void* data;
  uint32_t size;
};

const Block kBlocks[] = {
    {0x00030001, kUserTimeOffset, sizeof(kUserTimeOffset)},
    {0x00050005, kStereoCamera, sizeof(kStereoCamera)},
    {0x00070001, kSoundOutput, sizeof(kSoundOutput)},
    {0x000A0000, kUsername, sizeof(kUsername)},
    {0x000A0001, kBirthday, sizeof(kBirthday)},
    {0x000A0002, kLanguage, sizeof(kLanguage)},
    {0x000B0000, kCountryInfo, sizeof(kCountryInfo)},
    {0x000C0000, kRestrictedPhotoExchange, sizeof(kRestrictedPhotoExchange)},
    {0x000D0000, kEulaVersion, sizeof(kEulaVersion)},
};

class Cfg : public Service {
 public:
  Cfg() : Service("cfg:u") {}

  void Handle(uint32_t* cmd) override {
    const uint32_t id = cmd[0] >> 16;
    switch (id) {
      case 0x0001:  // GetConfigInfoBlk2(size, block id, output buffer)
        GetConfig(cmd);
        return;
      case 0x0002:  // SecureInfoGetRegion
      case 0x0004:  // IsCoppacsSupported
      case 0x0005:  // GetSystemModel
      case 0x0006:  // GetModelNintendo2DS: 1 means not a 2DS
        cmd[0] = Header(id, 2, 0);
        cmd[2] = id == 0x0002   ? kRegionChina
                 : id == 0x0005 ? kModelCtr
                 : id == 0x0006 ? 1
                                : 0;
        cmd[1] = kResultSuccess;
        return;
      case 0x0003:  // GenHashConsoleUnique(salt)
        cmd[0] = Header(0x3, 3, 0);
        cmd[1] = kResultSuccess;
        cmd[2] = 0x0D5E1A5E;
        cmd[3] = 0;
        return;
      default:
        Unknown(cmd);
    }
  }

 private:
  void GetConfig(uint32_t* cmd) {
    const uint32_t size = cmd[1];
    const uint32_t block_id = cmd[2];
    const uint32_t descriptor = cmd[3];
    auto* out = reinterpret_cast<TAny*>(cmd[4]);
    const Block* block = nullptr;
    for (const Block& b : kBlocks) {
      if (b.id == block_id) {
        block = &b;
      }
    }
    if (!block || block->size != size || descriptor >> 4 != size) {
      RDebug::Printf(GAME_TAG " cfg block 0x%08x size %u desc 0x%x", block_id,
                     size, descriptor);
      Fatal("unknown or mis-sized config block", block_id);
    }
    Mem::Copy(out, block->data, size);
    cmd[0] = Header(0x1, 1, 2);
    cmd[1] = kResultSuccess;
    cmd[2] = descriptor;
    cmd[3] = reinterpret_cast<uint32_t>(out);
  }
};

}  // namespace

Service* NewCfgService() { return new Cfg; }

}  // namespace ctr
