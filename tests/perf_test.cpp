#include <cassert>
#include <cstring>
#include <string>

#include "config_parse.h"
#include "gpu/constant_upload.h"
#include "gpu/perf_format.h"
#include "gpu/perf_hud_layout.h"
#include "gpu/program_warmup.h"
#include "gpu/stall_format.h"

namespace {

int CountCommas(const char* s) {
  int c = 0;
  for (; *s; ++s) {
    if (*s == ',') ++c;
  }
  return c;
}

void TestIniParser() {
  const char ini[] =
      "# comment\n"
      "  ; semicolon comment\r\n"
      "show_fps = 1\n"
      "show_fps_extra=9\n"
      "perf_log = -2  # inline\n"
      "  show_fps=2\r\n"
      "bad=abc\n";
  int v = 99;
  assert(oot3d::ParseIniInt(ini, sizeof(ini) - 1, "show_fps", &v));
  assert(v == 2);
  assert(oot3d::ParseIniInt(ini, sizeof(ini) - 1, "perf_log", &v));
  assert(v == -2);
  assert(!oot3d::ParseIniInt(ini, sizeof(ini) - 1, "bad", &v));
  assert(v == -2);
  assert(!oot3d::ParseIniInt(ini, sizeof(ini) - 1, "missing", &v));
  assert(v == -2);
}

void TestHud() {
  oot3d::gpu::PerfWindow s;
  auto& c = s.counters;
  s.sec_ms = 1000;
  s.uptime_ms = 5000;
  s.frames = 20;
  c.draws = 1800;
  c.verts = 420000;
  c.cmd_us = 220000;
  c.draw_us = 100000;
  c.tex_us = 40000;
  c.swap_us = 160000;
  s.total_cpu_pct = 89;

  char l1[64]{};
  char l2[64]{};
  oot3d::gpu::FormatHudLines(s, 1, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "20.0 FPS  50MS");
  assert(std::string(l2).empty());

  oot3d::gpu::FormatHudLines(s, 2, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "20.0 FPS 50MS D:90 V:21K");
  assert(std::string(l2) == "CMD:11 DRW:5 TX:2 SWP:8 CPU:89%");

  s.total_cpu_pct = -1;
  c.verts = 5000;  // 250/frame (<1K)
  oot3d::gpu::FormatHudLines(s, 2, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "20.0 FPS 50MS D:90 V:250");
  assert(std::string(l2) == "CMD:11 DRW:5 TX:2 SWP:8 CPU:--");

  s.sec_ms = 0;
  s.frames = 0;
  oot3d::gpu::FormatHudLines(s, 1, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "0.0 FPS  0MS");

  using oot3d::gpu::DrawTiming;
  assert(!DrawTiming(0, 0) && !DrawTiming(0, 1) && !DrawTiming(1, 1));
  assert(DrawTiming(2, 0) && DrawTiming(2, 1) && DrawTiming(0, 2));
}

void TestCsv() {
  oot3d::gpu::PerfWindow s;
  s.sec_ms = 1000;
  s.frames = 25;
  s.counters.cmd_lists = 1;
  s.counters.draw_us = 2;
  s.shared.fs_reads = 3;
  s.dsp_mixes = 205;
  s.gauges.unfocused = 4;
  oot3d::gpu::PerfCounters sum;
  sum.Add(s.counters);
  sum.Add(s.counters);
  assert(sum.cmd_lists == 2 && sum.draw_us == 4);

  const std::string header = oot3d::gpu::PerfCsvHeader();
  assert(header.starts_with("uptime_ms,sec_ms,frames,fps,draw_timing,"));
  assert(header.find(",first_draw_us,rows_93,") != std::string::npos);
  assert(header.find(",draw_us,fs_reads,") != std::string::npos);
  assert(header.find(",stall_log,stall_lost,prewarmed,") != std::string::npos);
  assert(header.ends_with(",unfocused,cull_px\n"));
  for (auto retired : {"skipped_frames", "probe_cpu_us", "gsp_unlock_us",
                       "palette_changed", "cull_cpu_us", "svcs", "uniform_cpu_us",
                       "program_hash_hits"}) {
    assert(header.find(retired) == std::string::npos);
  }
  char row[oot3d::gpu::kPerfCsvRowMax];
  const int n = oot3d::gpu::FormatPerfCsvRow(s, row, sizeof(row));
  assert(n > 0 && row[n - 1] == '\n' && !row[n]);
  const std::string text = row;
  assert(text.starts_with("0,1000,25,25.0,1,-1,-1,-1,-1,205,1,0,"));
  assert(text.find(",2,3,") != std::string::npos && text.ends_with(",4,0\n"));
  assert(CountCommas(header.c_str()) == CountCommas(row));
  assert(!oot3d::gpu::FormatPerfCsvRow(s, row, 64));
  // Every column at its widest still fits the runtime's buffer.
  s.uptime_ms = s.frames = s.dsp_mixes = ~0u;
  s.sec_ms = 1;
  std::memset(&s.counters, 0xFF, sizeof(s.counters));
  std::memset(&s.shared, 0xFF, sizeof(s.shared));
  std::memset(&s.gauges, 0xFF, sizeof(s.gauges));
  assert(oot3d::gpu::FormatPerfCsvRow(s, row, sizeof(row)) > 0);
}

void TestPaletteUpload() {
  using namespace oot3d::gpu;
  PicaState state{};
  ConstantUpload upload;
  VertexConstants layout;
  layout.rigid_palette = true;
  layout.count = 1 + kSkinBoneRows;
  layout.source[0] = 93;
  for (unsigned i = 0; i < kSkinBoneRows; ++i) {
    layout.source[1 + i] = kSkinBoneBase + i;
    state.uniforms[kSkinBoneBase + i][0] = float(i);
  }
  const auto prepare = [&](unsigned rows) {
    return upload.Prepare(state, layout, state.uniform_generation, layout.count,
                          rows);
  };
  auto span = prepare(3);
  assert(span.first == 0 && span.end == 4);
  assert(!prepare(3).end);
  // A larger mesh arrives with the same generation, including version zero.
  span = prepare(30);
  assert(span.first == 4 && span.end == 31);
  assert(upload.packed[30][0] == 29);
  state.uniforms[49][0] = -1;
  ++state.uniform_versions[49];
  ++state.uniform_generation;
  assert(!prepare(6).end && upload.packed[30][0] == 29);
  span = prepare(30);
  assert(span.first == 30 && span.end == 31);
  assert(upload.packed[30][0] == -1);
  ++state.uniform_versions[20];
  ++state.uniform_versions[93];
  ++state.uniform_generation;
  span = prepare(3);
  assert(span.first == 0 && span.end == 2);
  assert(!prepare(30).end);
  ConstantUpload limited;
  assert(limited.Prepare(state, layout, 0, 5, 30).end == 5);
  ConstantUpload general;
  layout.rigid_palette = false;
  assert(general.Prepare(state, layout, 0, 31, 0).end == 31);
  assert(!general.Prepare(state, layout, 1, 31, 0).end);
  // Noncontiguous changes still upload the full span, including the gap.
  ++state.uniform_versions[21];
  ++state.uniform_versions[49];
  span = general.Prepare(state, layout, 2, 31, 0);
  assert(span.first == 2 && span.end == 31);
  ConstantUpload wide;
  layout.count = 96;
  for (int i = 0; i < layout.count; ++i) {
    layout.source[i] = i;
  }
  assert(wide.Prepare(state, layout, 0, 96, 0).end == 96);
  ++state.uniform_versions[1];
  ++state.uniform_versions[93];
  span = wide.Prepare(state, layout, 1, 96, 0);
  assert(span.first == 1 && span.end == 94);
  assert(!wide.Prepare(state, layout, 2, 96, 0).end);
}

void TestWarmup() {
  using namespace oot3d::gpu::warmup;
  const Entry a{"vertex1", "fragment1", 0x125, 9999, true};
  const Entry b{"vertex2", "fragment2", 0xffff, 0, false};
  std::string bytes;
  std::vector<Entry> decoded;
  assert(Encode({a, b}, "test", bytes) == 2);
  assert(Decode(bytes, "test", decoded) && decoded.size() == 2);
  assert(decoded[0].vertex == a.vertex && decoded[0].mask == a.mask &&
         decoded[0].cost_us == a.cost_us && decoded[0].split);
  assert(decoded[1].fragment == b.fragment && !decoded[1].split);
  assert(!Decode(bytes, "next", decoded) && decoded.empty());
  for (unsigned i = 0; i < bytes.size(); ++i) {
    assert(!Decode(std::string_view(bytes).substr(0, i), "test", decoded));
    bytes[i] ^= 1;
    assert(!Decode(bytes, "test", decoded) && decoded.empty());
    bytes[i] ^= 1;
  }
  // Invalid lengths must be rejected even with an intact checksum.
  std::memset(bytes.data() + 9 + 8, 0xff, 8);
  const auto sum =
      Checksum(std::string_view(bytes).substr(0, bytes.size() - 4));
  std::memcpy(bytes.data() + bytes.size() - 4, &sum, 4);
  assert(!Decode(bytes, "test", decoded) && decoded.empty());
  assert(Encode(std::vector<Entry>(100, a), "test", bytes) == kMaxPrograms);
  assert(Decode(bytes, "test", decoded) && decoded.size() == kMaxPrograms);
  std::string large(kMaxStage, 'a');
  Entry largest{large, large, 1, 42, false};
  assert(Encode(std::vector<Entry>(20, largest), "test", bytes) == 3);
  assert(bytes.size() <= kMaxBytes && Decode(bytes, "test", decoded));
  large[10] = '\0';
  assert(Encode({largest}, "test", bytes) == 0);
  assert(!Decode(bytes, "test", decoded));
}

void TestStallBatch() {
  using namespace oot3d::stall;
  static_assert(Threshold(32768, 2000) == 66);
  static_assert(Threshold(32768, 15000) == 492);
  static_assert(Threshold(1000000, 15000) == 15000);
  Batch batch;
  batch.Push({Kind::Start, 0, 1, 1, 0});
  assert(batch.Seal(2, 1000, 32768, false) == 0);
  assert(batch.used == 2 && batch.records[1].kind == Kind::Sync);
  for (unsigned i = 0; i < Batch::kCapacity; ++i) {
    batch.Push({Kind::List, 0, i, i + 500, 13});
  }
  assert(batch.Seal(5000, 2000, 32768, true) == 4);
  assert(batch.used == Batch::kCapacity && !batch.dropped);
  assert(batch.records[batch.used - 2].kind == Kind::Stop);
  const auto& sync = batch.records[batch.used - 1];
  assert(sync.kind == Kind::Sync && sync.detail == 4);
  assert(sync.begin == 5000 && sync.end == 2000 && sync.aux == 32768);
}

void TestHudVertices() {
  float buf[96 * 6 * 4]{};
  assert(oot3d::gpu::BuildHudVertices("", "", false, buf, 96) == 0);
  const int verts = oot3d::gpu::BuildHudVertices("20.0 FPS  50MS", "", false,
                                                 buf, 96);
  // 1 backdrop quad + 11 non-space glyphs ("20.0", "FPS", "50MS") = 12 * 6 = 72.
  assert(verts == 72);
  const int capped = oot3d::gpu::BuildHudVertices(
      "20.0 FPS 50MS D:90 V:21K", "CMD:11 DRW:5 TX:2 SWP:8 CPU:89%", true, buf,
      10);
  assert(capped == 60);
  assert(oot3d::gpu::HudGlyphCell('A') == 11);
  assert(oot3d::gpu::HudGlyphCell('z') == 36);
  assert(oot3d::gpu::HudGlyphCell('+') == 42);
  assert(oot3d::gpu::HudGlyphCell(' ') == -1);
}

}  // namespace

int main() {
  TestIniParser();
  TestHud();
  TestCsv();
  TestWarmup();
  TestPaletteUpload();
  TestStallBatch();
  TestHudVertices();
  return 0;
}
