// Engine-level HLE hooks: guest functions of CTR-P-AQEW whose entry word is
// replaced by a branch to a per-hook stub (equal-length, after relocation).
#pragma once

#include <cstdint>

namespace oot3d::engine {

// The guest's r0-r12 and LR as the stub pushed them.
struct HookFrame {
  std::uint32_t r[13];
  std::uint32_t lr;
};

struct HookSite {
  std::uint32_t orig;      // original guest address of the function entry
  std::uint32_t expected;  // code.bin word at `orig`, checked before patching
  const char* name;
};

enum HookId : std::uint32_t {
  kDrawElements,   // per-primitive index draw command emitter
  kStaticMesh,     // room / static model shape draw
  kSkinnedMesh,    // second shape draw path (actors)
  kStreamEnd,      // commits a block written straight into the frame list
  kProbeFirst,     // engine_hle=4: renderer methods measured for stream bytes
  kHookCount = kProbeFirst + 24,
};

inline constexpr HookSite kSites[kHookCount] = {
    {0x002F29D8, 0xE92D47F0, "draw_elements"},
    {0x0013A52C, 0xE92D4FF0, "static_mesh"},
    {0x004AACA0, 0xE92D43F0, "skinned_mesh"},
    {0x003177D0, 0xE92D4010, "stream_end"},
    {0x004AB27C, 0xE92D4010, "draw_shape"},
    {0x0013A784, 0xE92D5FF0, "static_meshes"},
    {0x0012EBE0, 0xE92D41F0, "g_12ebe0"},
    {0x0014E3E0, 0xE92D4038, "replay_record"},
    {0x0012ED4C, 0xE92D03F0, "g_12ed4c"},
    {0x0012EDF4, 0xE92D4FFF, "g_12edf4"},
    {0x00163F0C, 0xE92D5FF0, "g_163f0c"},
    {0x001646D0, 0xE92D4FF3, "g_1646d0"},
    {0x00168470, 0xE92D47F0, "g_168470"},
    {0x00168A04, 0xE92D4FF0, "g_168a04"},
    {0x0016D8BC, 0xE92D5FF0, "g_16d8bc"},
    {0x00260D2C, 0xE92D01F0, "g_260d2c"},
    {0x002668D4, 0xE92D4FF0, "g_2668d4"},
    {0x002D9594, 0xE92D47F0, "g_2d9594"},
    {0x002D9C98, 0xE92D07F0, "g_2d9c98"},
    {0x002D9D7C, 0xE92D4FF7, "g_2d9d7c"},
    {0x0031DCEC, 0xE92D4FFF, "g_31dcec"},
    {0x0031DF9C, 0xE92D4FFF, "g_31df9c"},
    {0x004C293C, 0xE92D5FF0, "g_4c293c"},
    {0x004CDE50, 0xE92D01F0, "g_4cde50"},
    {0x004CDFF0, 0xE92D4FF0, "g_4cdff0"},
    {0x004CE438, 0xE92D0070, "g_4ce438"},
    {0x004CE644, 0xE92D01F0, "g_4ce644"},
    {0x004CE7BC, 0xE92D0070, "g_4ce7bc"},
};

// 0 disables every hook (default); 1 counts calls in shadow mode; 2 also
// tags each shape draw with its engine object for the GPU thread; 3 passes
// every committed command block to the GPU thread instead; 4 measures
// how many command bytes each probed method writes (diagnostic).
void Configure(int mode);
bool Enabled();
bool Tagging();
// Mode 3: marks are committed blocks with a size.
bool Blocks();
// Whether the loader should install hook `id` in the current mode.
bool Wanted(std::uint32_t id);

// Where in the command stream a shape draw starts writing, and its object.
struct Mark {
  std::uint32_t addr;    // host address of the first command word
  std::uint32_t object;  // engine shape object, or the block's caller
  std::uint32_t size;    // block bytes (mode 3), 0 for a shape mark
};

// GPU thread: the marks inside the list [begin, end), in address order,
// ending with a sentinel at ~0. Marks are hints only; others wait for
// their own list and expire after a few lists.
const Mark* CollectMarks(std::uint32_t begin, std::uint32_t end);

// Returns 0 when the call was handled, else where the guest resumes.
extern "C" std::uint32_t oot3d_hook_dispatch(std::uint32_t id, HookFrame* frame);

// Exit hooks reuse the dispatcher with this bit set in the id.
inline constexpr std::uint32_t kExit = 0x80;

// Called by the loader for each hook; `resume` runs the displaced entry word
// and `exit` is the stub a hooked call returns through when timed.
void SetStubs(std::uint32_t id, std::uint32_t resume, std::uint32_t exit);

}  // namespace oot3d::engine
