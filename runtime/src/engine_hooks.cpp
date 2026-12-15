#include "engine_hooks.h"

#include <e32debug.h>

#include <algorithm>
#include <atomic>
#include <vector>
#include <unordered_map>
#include <unordered_set>

#include "hle/memory.h"

#include "gpu/perf_stats.h"
#include "runtime.h"

namespace oot3d::engine {

namespace {

int gMode = 0;

// Single producer (the guest render thread), single consumer (GPU thread).
constexpr std::uint32_t kRing = 2048;
Mark gRing[kRing];
std::atomic<std::uint32_t> gHead{0}, gTail{0};
std::uint32_t gDropped = 0, gPushed = 0, gHeapCursor = 0, gOtherCursor = 0;

void PushMark(std::uint32_t object) {
  const auto* ctx = reinterpret_cast<const std::uint32_t*>(object + 0x18);
  const std::uint32_t cmdbuf = ctx[0];
  const std::uint32_t linear = LinearBase();
  if (cmdbuf - linear >= LinearSize() && cmdbuf - RegionBase(0) >= HeapSize())
    return;
  const std::uint32_t cursor = reinterpret_cast<const std::uint32_t*>(cmdbuf)[2];
  if (cursor - linear >= LinearSize()) {
    if (cursor - RegionBase(0) < HeapSize()) ++gHeapCursor; else ++gOtherCursor;
    return;
  }
  if (++gPushed % 3000 == 0)
    RDebug::Printf("OOT3D engine marks pushed=%u heap=%u other=%u dropped=%u",
                   gPushed, gHeapCursor, gOtherCursor, gDropped);
  const std::uint32_t tail = gTail.load(std::memory_order_relaxed);
  if (tail - gHead.load(std::memory_order_acquire) >= kRing) {
    ++gDropped;
    return;
  }
  gRing[tail % kRing] = {cursor, object, 0};
  gTail.store(tail + 1, std::memory_order_release);
}

void PushRing(const Mark& m) {
  const std::uint32_t tail = gTail.load(std::memory_order_relaxed);
  if (tail - gHead.load(std::memory_order_acquire) >= kRing) {
    ++gDropped;
    return;
  }
  gRing[tail % kRing] = m;
  gTail.store(tail + 1, std::memory_order_release);
}

// Mode 3: the stream "end" function is about to commit [base, cursor).
void PushBlock(std::uint32_t ctx, std::uint32_t lr) {
  const auto* buf =
      reinterpret_cast<const std::uint32_t*>(*reinterpret_cast<const std::uint32_t*>(ctx));
  const std::uint32_t base = buf[1], size = buf[2] - base;
  if (!size) return;
  if (base - LinearBase() >= LinearSize() || size >= 0x4000) {
    ++gOtherCursor;
    return;
  }
  PushRing({base, HostToOrig(lr), size});
  if (++gPushed % 30000 == 0)
    RDebug::Printf("OOT3D engine blocks pushed=%u other=%u dropped=%u", gPushed, gOtherCursor,
                   gDropped);
}
std::uint32_t gResume[kHookCount] = {};
std::uint32_t gExit[kHookCount] = {};

// Probe mode: command bytes written between entry and exit of each method,
// measured on the stream of the last shape draw's command buffer.
std::uint32_t gCmdbuf = 0, gStaticCmdbuf = 0;
struct ProbeFrame {
  std::uint32_t lr, cursor, static_cursor;
};
struct Probe {
  ProbeFrame stack[16];
  std::uint32_t depth = 0, calls = 0, bytes = 0, big = 0, max = 0;
  std::uint32_t static_bytes = 0, static_big = 0, static_max = 0;
  std::uint32_t callers[4] = {}, caller_calls[4] = {}, other_callers = 0;
};
Probe gProbes[kHookCount];
std::uint32_t gProbeCalls = 0;
std::uint64_t gProbeWindow = 0;

// The global frame list write pointer that "end" advances.
std::uint32_t Cursor() { return *reinterpret_cast<const std::uint32_t*>(OrigToHost(0x0055ACD0)); }
std::uint32_t StaticCursor() {
  if (!gStaticCmdbuf) return 0;
  return reinterpret_cast<const std::uint32_t*>(gStaticCmdbuf)[2];
}
void Measure(std::uint32_t before, std::uint32_t after, std::uint32_t& bytes,
             std::uint32_t& big, std::uint32_t& max) {
  if (!before || after <= before || after - before >= 0x100000) return;
  const std::uint32_t delta = after - before;
  bytes += delta;
  if (delta >= 1104) ++big;
  if (delta > max) max = delta;
}

void ReportProbes() {
  const std::uint64_t now = gpu::PerfNowUs();
  RDebug::Printf("OOT3D probe window_ms=%u", unsigned((now - gProbeWindow) / 1000));
  for (std::uint32_t id = kProbeFirst; id < kHookCount; ++id) {
    auto& p = gProbes[id];
    if (!p.calls) continue;
    RDebug::Printf(
        "OOT3D probe %s calls=%u bytes=%u big=%u max=%u static=%u/%u/%u callers=%08x:%u "
        "%08x:%u %08x:%u %08x:%u other=%u",
        kSites[id].name, p.calls, p.bytes, p.big, p.max, p.static_bytes, p.static_big,
        p.static_max, p.callers[0], p.caller_calls[0],
        p.callers[1], p.caller_calls[1], p.callers[2], p.caller_calls[2], p.callers[3],
        p.caller_calls[3], p.other_callers);
    const std::uint32_t depth = p.depth;
    ProbeFrame stack[16];
    std::copy(p.stack, p.stack + 16, stack);
    p = {};
    p.depth = depth;
    std::copy(stack, stack + 16, p.stack);
  }
  gProbeWindow = now;
  gProbeCalls = 0;
}

// Blocks committed by the stream "end" function, by region of their start.
struct Commit {
  std::uint32_t calls = 0, linear = 0, heap = 0, image = 0, other = 0;
  std::uint32_t linear_bytes = 0, heap_bytes = 0, image_bytes = 0, big = 0;
  std::uint32_t logged = 0;
  std::uint32_t callers[8] = {}, caller_calls[8] = {}, caller_bytes[8] = {}, caller_big[8] = {};
  std::uint32_t caller_same[8] = {}, same_bytes = 0, bytes = 0;
};
Commit gCommit;
// Block hashes of the current and previous window: a hit means the very same
// bytes were committed recently (a candidate for reusing its translation).
std::unordered_set<std::uint64_t> gBlocksNow, gBlocksPrev;

std::uint64_t HashBlock(const std::uint32_t* w, std::uint32_t words) {
  std::uint64_t h = 1469598103934665603ull;
  for (std::uint32_t i = 0; i < words; ++i) h = (h ^ w[i]) * 1099511628211ull;
  return h ^ words;
}

void NoteCommit(std::uint32_t ctx, std::uint32_t lr) {
  const auto* buf = reinterpret_cast<const std::uint32_t*>(*reinterpret_cast<const std::uint32_t*>(ctx));
  const std::uint32_t base = buf[1], cursor = buf[2], size = cursor - base;
  auto& c = gCommit;
  ++c.calls;
  if (size >= 1104) ++c.big;
  if (base - LinearBase() < LinearSize()) {
    ++c.linear;
    c.linear_bytes += size;
  } else if (base - RegionBase(0) < HeapSize()) {
    ++c.heap;
    c.heap_bytes += size;
  } else if (HostToOrig(base) - 0x00100000u < gImage.orig_end - 0x00100000u) {
    ++c.image;
    c.image_bytes += size;
  } else {
    ++c.other;
  }
  const std::uint32_t caller = HostToOrig(lr);
  bool same = false;
  if (size && size < 0x4000 && base - LinearBase() < LinearSize()) {
    const std::uint64_t h = HashBlock(reinterpret_cast<const std::uint32_t*>(base), size / 4);
    same = gBlocksNow.count(h) || gBlocksPrev.count(h);
    gBlocksNow.insert(h);
    c.bytes += size;
    if (same) c.same_bytes += size;
  }
  for (int k = 0; k < 8; ++k) {
    if (c.caller_calls[k] && c.callers[k] != caller) continue;
    c.callers[k] = caller;
    ++c.caller_calls[k];
    c.caller_bytes[k] += size;
    if (size >= 1104) ++c.caller_big[k];
    if (same) ++c.caller_same[k];
    break;
  }
  if (c.logged < 12 && size >= 1104) {
    ++c.logged;
    RDebug::Printf("OOT3D commit base=%08x orig=%08x size=%u caller=%08x", base, HostToOrig(base), size, HostToOrig(lr));
  }
  if (c.calls >= 3000) {
    RDebug::Printf(
        "OOT3D commit calls=%u big=%u linear=%u/%u heap=%u/%u image=%u/%u other=%u", c.calls,
        c.big, c.linear, c.linear_bytes, c.heap, c.heap_bytes, c.image, c.image_bytes, c.other);
    RDebug::Printf("OOT3D commit identical_bytes=%u/%u", c.same_bytes, c.bytes);
    for (int k = 0; k < 8 && c.caller_calls[k]; ++k)
      RDebug::Printf("OOT3D commit caller=%08x calls=%u avg=%u big=%u identical=%u", c.callers[k],
                     c.caller_calls[k], c.caller_bytes[k] / c.caller_calls[k], c.caller_big[k],
                     c.caller_same[k]);
    gBlocksPrev.swap(gBlocksNow);
    gBlocksNow.clear();
    const std::uint32_t logged = c.logged;
    c = {};
    c.logged = logged;
  }
}

std::uint32_t ProbeEnter(std::uint32_t id, HookFrame* f) {
  auto& p = gProbes[id];
  if (kSites[id].orig == 0x003177D0) NoteCommit(f->r[0], f->lr);
  if (p.depth >= 16) Fatal("engine probe too deep", id);
  if (id < kHookCount && kSites[id].orig == 0x0013A784) {
    const std::uint32_t cmdbuf = *reinterpret_cast<const std::uint32_t*>(f->r[0] + 0x24);
    if (cmdbuf != gStaticCmdbuf) {
      gStaticCmdbuf = cmdbuf;
      const std::uint32_t cursor = StaticCursor();
      static int logged = 0;
      if (logged++ < 4)
        RDebug::Printf("OOT3D probe static cmdbuf=%08x cursor=%08x linear=%d heap=%d", cmdbuf,
                       cursor, cursor - LinearBase() < LinearSize(),
                       cursor - RegionBase(0) < HeapSize());
    }
  }
  p.stack[p.depth++] = {f->lr, Cursor(), StaticCursor()};
  const std::uint32_t caller = HostToOrig(f->lr);
  int k = 0;
  while (k < 4 && p.caller_calls[k] && p.callers[k] != caller) ++k;
  if (k < 4) {
    p.callers[k] = caller;
    ++p.caller_calls[k];
  } else {
    ++p.other_callers;
  }
  f->lr = gExit[id];
  return gResume[id];
}

std::uint32_t ProbeExit(std::uint32_t id) {
  auto& p = gProbes[id];
  if (!p.depth) Fatal("engine probe exit", id);
  const ProbeFrame frame = p.stack[--p.depth];
  ++p.calls;
  Measure(frame.cursor, Cursor(), p.bytes, p.big, p.max);
  Measure(frame.static_cursor, StaticCursor(), p.static_bytes, p.static_big, p.static_max);
  if (!gProbeWindow) gProbeWindow = gpu::PerfNowUs();
  if (++gProbeCalls >= 20000) ReportProbes();
  return frame.lr;
}


// One active timed call per mesh hook; the shape draws do not nest.
struct Active {
  std::uint32_t lr = 0;
  std::uint64_t start = 0;
};
Active gActive[kHookCount];

// Shadow statistics; the hooked functions run on the guest render thread.
struct Stats {
  std::uint32_t calls[kHookCount] = {};
  std::uint32_t mesh_draws[kHookCount] = {};
  std::uint32_t other_draws = 0;
  std::uint32_t indices = 0;
  std::uint64_t us[kHookCount] = {};
  std::uint64_t window_start = 0;
  std::uint32_t current = kHookCount;  // innermost mesh hook seen
};
Stats gStats;

// Identity stability probe: how often each shape object repeats.
struct Seen {
  std::uint32_t calls = 0, mat = 0, geom = 0, changes = 0, cursor_moves = 0;
  std::uint32_t cursor = 0;
};
std::unordered_map<std::uint32_t, Seen> gSeen;

void Report() {
  const std::uint64_t now = gpu::PerfNowUs();
  RDebug::Printf(
      "OOT3D engine draws=%u static_mesh=%u/%u skinned_mesh=%u/%u other=%u "
      "indices=%u wall_ms=%u static_us=%u skinned_us=%u",
      gStats.calls[kDrawElements], gStats.calls[kStaticMesh],
      gStats.mesh_draws[kStaticMesh], gStats.calls[kSkinnedMesh],
      gStats.mesh_draws[kSkinnedMesh], gStats.other_draws, gStats.indices,
      unsigned((now - gStats.window_start) / 1000), unsigned(gStats.us[kStaticMesh]),
      unsigned(gStats.us[kSkinnedMesh]));
  std::uint32_t changes = 0, repeated = 0;
  for (const auto& [obj, seen] : gSeen) {
    changes += seen.changes;
    repeated += seen.calls > 1;
  }
  RDebug::Printf("OOT3D engine objects=%u repeated=%u identity_changes=%u",
                 unsigned(gSeen.size()), repeated, changes);
  gSeen.clear();
  gStats = {};
  gStats.window_start = now;
}

// Return address ranges of the shape draw functions that call the emitter.
std::uint32_t Caller(std::uint32_t lr) {
  const std::uint32_t orig = HostToOrig(lr);
  if (orig >= 0x0013A52C && orig < 0x0013A780) return kStaticMesh;
  if (orig >= 0x004AACA0 && orig < 0x004AB088) return kSkinnedMesh;
  return kHookCount;
}

}  // namespace

void Configure(int mode) { gMode = mode; }
bool Enabled() { return gMode != 0; }
bool Tagging() { return gMode == 2 || gMode == 3; }

// Mode 3 also wraps functions that write the frame list through the global
// pointer directly; each call becomes a block from its entry pointer.
bool DirectWriter(std::uint32_t id) {
  if (id < kProbeFirst) return false;
  switch (kSites[id].orig) {
    case 0x0012EBE0: case 0x00163F0C: case 0x001646D0: case 0x00168A04:
    case 0x0031DCEC: case 0x0031DF9C: case 0x0014E3E0:
      return true;
  }
  return false;
}
bool Blocks() { return gMode == 3; }
// Tagging needs only the shape draw entry; the rest is shadow statistics.
bool Wanted(std::uint32_t id) {
  if (gMode == 4) return id == kSkinnedMesh || id >= kProbeFirst;
  if (gMode == 3) return id == kStreamEnd || DirectWriter(id);
  if (gMode == 2) return id == kSkinnedMesh;
  return id < kStreamEnd;
}

namespace {
struct Pending {
  Mark mark;
  std::uint32_t list;  // consumer list counter when collected
};
std::vector<Pending> gPool;
std::vector<Mark> gList;
std::uint32_t gLists = 0;
constexpr std::uint32_t kMaxAge = 16;
}  // namespace

const Mark* CollectMarks(std::uint32_t begin, std::uint32_t end) {
  ++gLists;
  std::uint32_t head = gHead.load(std::memory_order_relaxed);
  const std::uint32_t tail = gTail.load(std::memory_order_acquire);
  for (; head != tail; ++head) gPool.push_back({gRing[head % kRing], gLists});
  gHead.store(head, std::memory_order_release);
  gList.clear();
  std::size_t kept = 0;
  for (const auto& p : gPool) {
    if (p.mark.addr - begin < end - begin) {
      gList.push_back(p.mark);
    } else if (gLists - p.list < kMaxAge) {
      gPool[kept++] = p;
    }
  }
  gPool.resize(kept);
  // Stable: a later mark at the same address (a rewritten buffer) wins.
  std::stable_sort(gList.begin(), gList.end(),
                   [](const Mark& a, const Mark& b) { return a.addr < b.addr; });
  std::size_t out = 0;
  for (std::size_t i = 0; i < gList.size(); ++i) {
    if (i + 1 < gList.size() && gList[i + 1].addr == gList[i].addr) continue;
    gList[out++] = gList[i];
  }
  gList.resize(out);
  gList.push_back({~0u, 0, 0});
  return gList.data();
}

void SetStubs(std::uint32_t id, std::uint32_t resume, std::uint32_t exit) {
  gResume[id] = resume;
  gExit[id] = exit;
}

extern "C" std::uint32_t oot3d_hook_dispatch(std::uint32_t id, HookFrame* f) {
  if (gMode == 4) {
    if (id & kExit) return ProbeExit(id & ~kExit);
    if (id >= kHookCount) Fatal("unknown engine hook", id);
    if (id == kSkinnedMesh) {
      gCmdbuf = *reinterpret_cast<const std::uint32_t*>(f->r[0] + 0x18);
      return gResume[id];
    }
    return ProbeEnter(id, f);
  }
  if (gMode == 3) {
    if (id & kExit) {
      id &= ~kExit;
      auto& p = gProbes[id];
      if (!p.depth) Fatal("engine block exit", id);
      const ProbeFrame frame = p.stack[--p.depth];
      const std::uint32_t cursor = Cursor();
      if (cursor > frame.cursor && cursor - frame.cursor < 0x10000)
        PushRing({frame.cursor, kSites[id].orig, cursor - frame.cursor});
      return frame.lr;
    }
    if (id >= kHookCount) Fatal("unknown engine hook", id);
    if (id == kStreamEnd) {
      PushBlock(f->r[0], f->lr);
      return gResume[id];
    }
    auto& p = gProbes[id];
    if (p.depth >= 16) Fatal("engine block too deep", id);
    p.stack[p.depth++] = {f->lr, Cursor(), 0};
    f->lr = gExit[id];
    return gResume[id];
  }
  if (id & kExit) {
    id &= ~kExit;
    if (id >= kHookCount || !gActive[id].lr) Fatal("engine hook exit", id);
    gStats.us[id] += gpu::PerfNowUs() - gActive[id].start;
    const std::uint32_t lr = gActive[id].lr;
    gActive[id].lr = 0;
    return lr;
  }
  if (id >= kHookCount) Fatal("unknown engine hook", id);
  if (gMode == 2) {
    PushMark(f->r[0]);
    return gResume[id];
  }
  if (id != kDrawElements) {
    if (gActive[id].lr) Fatal("nested engine hook", id);
    gActive[id] = {f->lr, gpu::PerfNowUs()};
    f->lr = gExit[id];
    if (id == kSkinnedMesh && gMode == 1) {
      const auto* obj = reinterpret_cast<const std::uint32_t*>(f->r[0]);
      auto& seen = gSeen[f->r[0]];
      const std::uint32_t mat = obj[0x350 / 4], geom = obj[0x354 / 4];
      if (seen.calls && (seen.mat != mat || seen.geom != geom)) ++seen.changes;
      seen.mat = mat;
      seen.geom = geom;
      ++seen.calls;
    }
  }
  if (!gStats.calls[id]++) {
    static bool first[kHookCount];
    if (!first[id]) {
      first[id] = true;
      RDebug::Printf("OOT3D engine first %s lr=0x%08x", kSites[id].name,
                     HostToOrig(f->lr));
    }
  }
  if (id == kDrawElements) {
    const std::uint32_t from = Caller(f->lr);
    if (from < kHookCount) {
      ++gStats.mesh_draws[from];
    } else {
      ++gStats.other_draws;
    }
    gStats.indices += f->r[2];
    if (gStats.calls[kDrawElements] >= 4000) Report();
  }
  return gResume[id];
}

}  // namespace oot3d::engine
