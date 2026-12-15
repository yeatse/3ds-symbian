#pragma once

#include <cstdint>

namespace oot3d::gpu::trace {
enum Mode {
  Live, Capture, Full, NoDraw, Small, Parse, Half, Quarter, Tiny, Clip,
  NoUniform, NoAttrib, Neither, Draw75, Draw50, Draw25, Profile,
  BaseStreams, PackedStreams, IndexedStreams, Separate, Grouped
};
inline Mode mode = Live;
inline bool command_read = false;
inline int threshold = 0;
inline int legacy = 0;
struct Calls {
  unsigned vertices, adjacent, unchanged;
  unsigned draws, uniforms, texture, attrib, toggle, program, buffer, fbo, upload;
  unsigned candidates;
  unsigned group_draws, group_indices, group_bytes;
  unsigned packed_bytes, ebo_indices, ebo_draws, index_cmp_bytes;
};
inline Calls calls{};
inline unsigned phase = 0;
inline bool Counting() { return mode != Live; }

struct Pass {
  Mode kind;
  const char* name;
};
constexpr Pass kSweep[] = {
    {Full, "full"}, {Half, "half"}, {Quarter, "quarter"}, {Tiny, "tiny"},
    {Clip, "clip"}, {Small, "small"}, {Parse, "parse"}, {Full, "repeat"},
    {NoDraw, "no_draw"}, {NoUniform, "no_uniform"}, {NoAttrib, "no_attrib"},
    {Neither, "neither"}, {NoDraw, "no_draw_end"}};
constexpr Pass kVariants[] = {
    {Draw75, "draw75"}, {Draw50, "draw50"}, {Draw25, "draw25"},
    {NoDraw, "no_draw"}, {Tiny, "tiny"}, {Profile, "profile"}};
constexpr unsigned kVariantsPerRound = sizeof(kVariants) / sizeof(Pass);
constexpr unsigned kSlots = 2 * kVariantsPerRound + 1;
constexpr unsigned kRounds = 12;

constexpr unsigned kStreamRounds = 8, kStreamSlots = 13;
constexpr Pass StreamPass(unsigned round, unsigned slot) {
  if (!(slot & 1)) return {BaseStreams, "base"};
  if (!((slot / 2 + round) & 1)) return {PackedStreams, "packed"};
  return {IndexedStreams, "indexed"};
}

constexpr Pass GroupPass(unsigned slot) {
  return slot & 1 ? Pass{Grouped, "grouped"} : Pass{Separate, "separate"};
}

constexpr Pass Interleaved(unsigned round, unsigned slot) {
  if (!(slot & 1)) return {Full, "full"};
  const unsigned n = kVariantsPerRound;
  const unsigned index = (slot / 2 + round) % n;
  return kVariants[round < n ? index : n - 1 - index];
}

// Four rotations cover each original draw equally, including a partial tail.
constexpr bool Keep(Mode m, unsigned ordinal, unsigned rotation) {
  const unsigned lane = (ordinal + rotation) & 3;
  switch (m) {
    case Draw75: return lane != 3;
    case Draw50: return !(lane & 1);
    case Draw25: return !lane;
    case NoDraw: case NoUniform: case NoAttrib: case Neither: case Parse:
      return false;
    default: return true;
  }
}
constexpr unsigned Expected(Mode m, unsigned total, unsigned rotation) {
  unsigned count = 0;
  for (unsigned i = 0; i < total; ++i) count += Keep(m, i, rotation);
  return count;
}
constexpr unsigned Prefix(Mode m, unsigned count, bool triangles) {
  if (count <= 3) return count;
  if (m == Tiny) return 3;
  if (m != Half && m != Quarter) return count;
  unsigned n = count / (m == Half ? 2u : 4u);
  if (triangles) n -= n % 3;
  return n < 3 ? 3 : n;
}
inline bool UniformEnabled() { return mode != NoUniform && mode != Neither; }
inline bool AttribEnabled() { return mode != NoAttrib && mode != Neither; }
inline unsigned DrawCount(unsigned count, bool triangles) {
  if (!Counting()) return count;
  if (!Keep(mode, calls.candidates++, phase)) return 0;
  static unsigned programs, changes;
  const unsigned current = calls.uniforms + calls.texture + calls.attrib +
                           calls.toggle + calls.buffer + calls.fbo + calls.upload;
  if (calls.draws && programs == calls.program) {
    ++calls.adjacent;
    if (current == changes) ++calls.unchanged;
  }
  programs = calls.program;
  changes = current;
  ++calls.draws;
  const unsigned n = Prefix(mode, count, triangles);
  calls.vertices += n;
  return n;
}

struct Stamp {
  std::uint64_t wall;
  std::int64_t cpu;
};
constexpr int CpuDelta(Stamp from, Stamp to) {
  return from.cpu >= 0 && to.cpu >= from.cpu
             ? static_cast<int>(to.cpu - from.cpu) : -1;
}

// Profile measures each driver draw and the gaps around them. Other passes
// sample only at block boundaries, always using the original draw ordinal.
enum Stage { Block = 1, Prepare, DriverDraw, Tail };
struct Segments {
  Stamp previous;
  unsigned peak_us, peak_at;
  int peak_cpu;
  Stage peak_stage;
  unsigned draw_us;
  int draw_cpu;
  bool backwards;

  void Mark(Stamp now, Stage stage, unsigned at) {
    if (now.wall < previous.wall) {
      backwards = true;
      return;
    }
    const unsigned elapsed = now.wall - previous.wall;
    const int cpu = CpuDelta(previous, now);
    if (stage == DriverDraw) {
      draw_us += elapsed;
      draw_cpu = cpu < 0 || draw_cpu < 0 ? -1 : draw_cpu + cpu;
    }
    if (elapsed > peak_us || !peak_at) {
      peak_us = elapsed;
      peak_cpu = cpu;
      peak_at = at;
      peak_stage = stage;
    }
    previous = now;
  }
};
inline Segments segments{};
void SaveParser();
void RestoreParser();
void ClearTargets();
}  // namespace oot3d::gpu::trace
