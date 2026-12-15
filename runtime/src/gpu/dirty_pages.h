#pragma once

#include <cstdint>

namespace oot3d::gpu {

// GPU thread only. Page aliases conservatively invalidate both ranges.
class DirtyPages {
 public:
  using Word = std::uint32_t;

  void Mark(Word addr, Word size) {
    if (!size) return;
    const Word first = addr >> 12;
    const Word last = (addr + size - 1) >> 12;
    if (last < first || last - first >= 1024) {
      all_ = ++clock_;
      return;
    }
    ++clock_;
    for (Word i = first; i <= last; ++i) pages_[i & kMask] = clock_;
  }

  Word Version(Word addr, Word size) const {
    Word latest = all_;
    const Word last = (addr + size - 1) >> 12;
    for (Word i = addr >> 12; i <= last; ++i) {
      const Word stamp = pages_[i & kMask];
      if (stamp > latest) latest = stamp;
    }
    return latest;
  }

 private:
  static constexpr Word kMask = 16383;
  Word clock_ = 0, all_ = 0;
  Word pages_[kMask + 1] = {};
};

inline DirtyPages gDirtyPages;
inline int gCacheMode = 1;  // 0 full validation, 1 reuse, 2 verify every reuse.

inline bool gLongRecheck = false;

// Both caches share a frame clock. Spread each new batch by byte count.
struct CheckSchedule {
  using Word = std::uint32_t;
  Word batch = 0, loads[16] = {};

  Word Assign(Word frame, Word bytes) {
    if (batch != frame) {
      batch = frame;
      for (auto& load : loads) load = 0;
    }
    Word best = 0;
    for (Word i = 1; i < 16; ++i)
      if (loads[i] < loads[best]) best = i;
    loads[best] += bytes;
    return 16 - best;
  }
};

inline CheckSchedule gCheckSchedule;

// Empty presents advance periodic deadlines but do not interrupt draw use.
inline std::uint32_t gDrawFrame = 1;

struct Validation {
  std::uint32_t version = 0, checked = 0, last = 0;
  std::uint32_t phase = 0;
  bool stable = false;

  enum Reason { Other, Page, Periodic, Gap };
  Reason reason = Other;

  bool Clean(std::uint32_t current, std::uint32_t frame,
             std::uint32_t draw_frame) {
    const bool consecutive = draw_frame - last <= 1;
    last = draw_frame;
    reason = Other;
    if (!gCacheMode || !stable) return false;
    if (current != version) {
      reason = Page;
      return false;
    }
    if (!consecutive) {
      reason = Gap;
      return false;
    }
    // Fold the same phase into eight slots when the sampling window changes.
    const auto mask = gLongRecheck ? 15u : 7u;
    const auto interval = 1 + ((phase - checked - 1) & mask);
    if (frame - checked < interval) return true;
    reason = Periodic;
    return false;
  }

  void Record(std::uint32_t current, std::uint32_t frame, bool same,
              std::uint32_t bytes) {
    // A forced check must not synchronize the next checks of a whole batch.
    if (same && !stable && gCacheMode)
      phase = (frame + gCheckSchedule.Assign(frame, bytes)) & 15u;
    version = current;
    checked = frame;
    stable = same;
  }
};

}  // namespace oot3d::gpu
