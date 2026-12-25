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

// Clean cache entries are still re-read every kPeriod frames, in case a
// guest write was never flushed. Both caches share one schedule, which spreads
// each batch of new entries by byte count.
struct CheckSchedule {
  using Word = std::uint32_t;
  static constexpr Word kPeriod = 8;
  Word batch = 0, loads[kPeriod] = {};

  Word Assign(Word frame, Word bytes) {
    if (batch != frame) {
      batch = frame;
      for (auto& load : loads) load = 0;
    }
    Word best = 0;
    for (Word i = 1; i < kPeriod; ++i)
      if (loads[i] < loads[best]) best = i;
    loads[best] += bytes;
    return kPeriod - best;
  }
};

inline CheckSchedule gCheckSchedule;

// Empty presents advance periodic deadlines but do not interrupt draw use.
inline std::uint32_t gDrawFrame = 1;

struct Validation {
  static constexpr std::uint32_t kMask = CheckSchedule::kPeriod - 1;
  std::uint32_t version = 0, checked = 0, last = 0;
  std::uint32_t phase = 0;
  bool stable = false;

  // True when the entry may be reused without reading guest memory: its pages
  // are unchanged, it was drawn last frame too, and its check is not due.
  bool Clean(std::uint32_t current, std::uint32_t frame,
             std::uint32_t draw_frame) {
    const bool consecutive = Touch(draw_frame);
    return Unchanged(current) && consecutive && !Due(frame);
  }

  // Notes a use; true when the entry was also used the frame before.
  bool Touch(std::uint32_t draw_frame) {
    const bool consecutive = draw_frame - last <= 1;
    last = draw_frame;
    return consecutive;
  }

  // No flush or DMA since the last read, which found the data stable.
  bool Unchanged(std::uint32_t current) const {
    return stable && current == version;
  }

  // The periodic re-read that catches unflushed guest writes.
  bool Due(std::uint32_t frame) const {
    return frame - checked >= 1 + ((phase - checked - 1) & kMask);
  }

  void Record(std::uint32_t current, std::uint32_t frame, bool same,
              std::uint32_t bytes) {
    // A forced check must not synchronize the next checks of a whole batch.
    if (same && !stable)
      phase = (frame + gCheckSchedule.Assign(frame, bytes)) & kMask;
    version = current;
    checked = frame;
    stable = same;
  }
};

}  // namespace oot3d::gpu
