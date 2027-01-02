#include <cassert>
#include <cstring>
#include <string>

#include "config_parse.h"
#include "gpu/constant_upload.h"
#include "gpu/perf_format.h"
#include "gpu/perf_hud_layout.h"
#include "gpu/program_warmup.h"
#include "gpu/stages.h"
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
  assert(ctr::ParseIniInt(ini, sizeof(ini) - 1, "show_fps", &v));
  assert(v == 2);
  assert(ctr::ParseIniInt(ini, sizeof(ini) - 1, "perf_log", &v));
  assert(v == -2);
  assert(!ctr::ParseIniInt(ini, sizeof(ini) - 1, "bad", &v));
  assert(v == -2);
  assert(!ctr::ParseIniInt(ini, sizeof(ini) - 1, "missing", &v));
  assert(v == -2);
}

void TestHud() {
  ctr::gpu::PerfWindow s;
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
  ctr::gpu::FormatHudLines(s, 1, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "20.0 FPS  50MS");
  assert(std::string(l2).empty());

  ctr::gpu::FormatHudLines(s, 2, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "20.0 FPS 50MS D:90 V:21K");
  assert(std::string(l2) == "CMD:11 SWP:8 CPU:89%");

  s.total_cpu_pct = -1;
  c.verts = 5000;  // 250/frame (<1K)
  ctr::gpu::FormatHudLines(s, 2, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "20.0 FPS 50MS D:90 V:250");
  assert(std::string(l2) == "CMD:11 SWP:8 CPU:--");

  s.sec_ms = 0;
  s.frames = 0;
  ctr::gpu::FormatHudLines(s, 1, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "0.0 FPS  0MS");

  using ctr::gpu::DrawTiming;
  assert(!DrawTiming(2, 0) && !DrawTiming(2, 1) && DrawTiming(2, 2));
}

void TestCsv() {
  ctr::gpu::PerfWindow s;
  s.sec_ms = 1000;
  s.frames = 25;
  s.counters.cmd_lists = 1;
  s.counters.draw_us = 2;
  s.shared.fs_reads = 3;
  s.dsp_mixes = 205;
  s.gauges.unfocused = 4;
  ctr::gpu::PerfCounters sum;
  sum.Add(s.counters);
  sum.Add(s.counters);
  assert(sum.cmd_lists == 2 && sum.draw_us == 4);

  const std::string header = ctr::gpu::PerfCsvHeader();
  assert(header.starts_with("uptime_ms,sec_ms,frames,fps,draw_timing,"));
  assert(header.find(",first_draw_us,first_check_us,warm_check_us,repeats,const_calls,const_rows,") != std::string::npos);
  assert(header.find(",draw_us,fs_reads,") != std::string::npos);
  assert(header.find(",stall_log,stall_lost,prewarmed,") != std::string::npos);
  assert(header.ends_with(",unfocused,cull_px\n"));
  for (auto retired : {"skipped_frames", "probe_cpu_us", "gsp_unlock_us",
                       "palette_changed", "cull_cpu_us", "svcs", "uniform_cpu_us",
                       "program_hash_hits"}) {
    assert(header.find(retired) == std::string::npos);
  }
  char row[ctr::gpu::kPerfCsvRowMax];
  const int n = ctr::gpu::FormatPerfCsvRow(s, row, sizeof(row));
  assert(n > 0 && row[n - 1] == '\n' && !row[n]);
  const std::string text = row;
  assert(text.starts_with("0,1000,25,25.0,1,-1,-1,-1,-1,205,1,0,"));
  assert(text.find(",2,3,") != std::string::npos && text.ends_with(",4,0\n"));
  assert(CountCommas(header.c_str()) == CountCommas(row));
  assert(!ctr::gpu::FormatPerfCsvRow(s, row, 64));
  // Every column at its widest still fits the runtime's buffer.
  s.uptime_ms = s.frames = s.dsp_mixes = ~0u;
  s.sec_ms = 1;
  std::memset(&s.counters, 0xFF, sizeof(s.counters));
  std::memset(&s.shared, 0xFF, sizeof(s.shared));
  std::memset(&s.gauges, 0xFF, sizeof(s.gauges));
  assert(ctr::gpu::FormatPerfCsvRow(s, row, sizeof(row)) > 0);
}

void TestPaletteUpload() {
  using namespace ctr::gpu;
  using Spans = std::vector<std::pair<int, int>>;
  // Skinned: named rows 0, 1, 90 and 93, and the bones.
  const std::string skinned =
      "uniform vec4 c[96];\nvoid main() {\n  r1.x = ((c[93].wwww) * (v7.xxxx)).x;\n"
      "  a0.x = int((r1.xxxx).x);\n  r2.x = dot(c[25 + a0.x], v0) + dot(c[27 + a0.x], v0);\n"
      "  o0 = c[0] + c[1] * c[90];\n}\n";
  const auto reads = ConstantReads::Find(skinned, 94);
  assert(reads.count == 64 && reads.palette == 2);
  assert(reads.rows[1] == 1 && reads.rows[2] == 25 && reads.rows[61] == 84 &&
         reads.rows[62] == 90 && reads.rows[63] == 93);
  // Anything else may read every row.
  auto all = [](const std::string& text, int count) {
    const auto r = ConstantReads::Find(text, count);
    return r.count == count && r.palette == -1 && r.rows[count - 1] == count - 1;
  };
  assert(all("void main() { a0.x = int(v1.z); o0 = c[8 + a0.x]; }", 96));
  assert(all(skinned + "c[60 + a0.x]", 94) && all(skinned + "c[a0.x]", 94));
  assert(all(skinned + "c[25 + a0.y]", 94) && all(skinned, 80));

  PicaState state{};
  VertexConstants layout;
  layout.count = 96;
  for (int i = 0; i < 96; ++i) {
    layout.source[i] = i;
    state.uniforms[i][0] = float(i);
  }
  uint32_t generation = 0;
  auto update = [&](ConstantUpload& upload, const ConstantReads& r, int bones) {
    Spans spans;
    upload.Update(state, layout, r, generation, bones, nullptr,
                  [&](int first, int end) { spans.push_back({first, end}); });
    return spans;
  };
  auto touch = [&](int row) {
    state.uniforms[row][0] += 100;
    ++state.uniform_versions[row];
    ++generation;
  };
  ConstantUpload upload;
  assert((update(upload, reads, 6) == Spans{{0, 2}, {25, 31}, {90, 94}}));
  assert(update(upload, reads, 6).empty() && update(upload, reads, 3).empty());
  // A larger mesh arrives with the same generation, including version zero.
  assert((update(upload, reads, 60) == Spans{{31, 63}, {63, 85}}));
  assert(upload.packed[84][0] == 84);
  // A bone the mesh leaves out waits for one that reads it.
  touch(40);
  assert(update(upload, reads, 6).empty() && upload.packed[40][0] == 40);
  assert((update(upload, reads, 18) == Spans{{40, 41}}) && upload.packed[40][0] == 140);
  // Rows the program never names are not sent; near ones share a call.
  touch(10), touch(0), touch(90), touch(93), touch(28), touch(33);
  assert((update(upload, reads, 60) == Spans{{0, 1}, {28, 29}, {33, 34}, {90, 94}}));
  ConstantUpload wide;
  assert((update(wide, ConstantReads::All(96), 0) == Spans{{0, 32}, {32, 64}, {64, 96}}));
  assert(update(wide, ConstantReads::All(96), 0).empty());
}

void TestWarmup() {
  using namespace ctr::gpu::warmup;
  const auto Programs = [](std::vector<Entry> programs) {
    List list;
    list.programs = std::move(programs);
    return list;
  };
  DrawState state{};
  state.blend = 1;
  state.blend_func[1] = 0x303;
  state.attributes[2] = {0x1406, 1, 3, 0, 0, 12, 0};
  const Entry a{"vertex1", "fragment1", 0x125, state};
  const Entry b{"vertex2", "fragment1", 0xffff, {}};
  Bytes bytes;
  List decoded;
  assert(Encode(Programs({a, b, a}), Programs({}), "test", bytes) == 2);
  assert(Decode(View(bytes), "test", decoded) && decoded.programs.size() == 2);
  assert(decoded.programs[0].vertex == a.vertex && decoded.programs[0].mask == a.mask);
  assert(!std::memcmp(&decoded.programs[0].state, &state, sizeof(state)));
  assert(decoded.programs[1].fragment == b.fragment);
  // Two interleaved attributes, the later one first, and one apart.
  DrawState layout{};
  for (int i : {0, 1, 3}) layout.attributes[i] = {0x1406, 1, 3, 0, 0, 24, 0};
  layout.attributes[3].stride = 12;
  std::uint32_t start[kMaxAttributes] = {112, 100, 0, 124}, buffer[kMaxAttributes] = {};
  SetStreams(layout, start, buffer);
  assert(layout.attributes[0].stream == 0 && layout.attributes[0].offset == 12);
  assert(layout.attributes[1].stream == 0 && layout.attributes[1].offset == 0);
  assert(layout.attributes[3].stream == 1 && layout.attributes[3].offset == 0);
  buffer[1] = 7;  // the same addresses in different buffers
  SetStreams(layout, start, buffer);
  assert(layout.attributes[0].offset == 0 && layout.attributes[1].stream == 1);
  // Both programs share one copy of the fragment source.
  assert(View(bytes).find("fragment1") == View(bytes).rfind("fragment1"));
  assert(!Decode(View(bytes), "next", decoded) && decoded.programs.empty());
  for (unsigned i = 0; i < bytes.size(); ++i) {
    assert(!Decode(View(bytes).substr(0, i), "test", decoded));
    bytes[i] ^= 1;
    assert(!Decode(View(bytes), "test", decoded) && decoded.programs.empty());
    bytes[i] ^= 1;
  }
  // Invalid lengths must be rejected even with an intact checksum.
  std::memset(bytes.data() + 9 + 4, 0xff, 4);
  const auto sum = Checksum(View(bytes).substr(0, bytes.size() - 4));
  std::memcpy(bytes.data() + bytes.size() - 4, &sum, 4);
  assert(!Decode(View(bytes), "test", decoded) && decoded.programs.empty());

  // This session's programs come first, earlier ones follow without repeats.
  const Entry c{"vertex3", "fragment3", 1, {}};
  assert(Encode(Programs({b}), Programs({a, b, c}), "test", bytes) == 3);
  assert(Decode(View(bytes), "test", decoded) && decoded.programs.size() == 3);
  assert(decoded.programs[0].vertex == b.vertex && decoded.programs[1].vertex == a.vertex &&
         decoded.programs[2].vertex == c.vertex);

  // A stage gets its programs from both lists, each once.
  List mine = Programs({b}), theirs = Programs({a, b, c});
  mine.uses = {{5, 0}};
  theirs.uses = {{5, 1}, {5, 2}, {6, 0}};
  auto chosen = Select(mine, theirs, 5);
  assert(chosen.size() == 2 && chosen[0]->vertex == b.vertex && chosen[1]->vertex == c.vertex);
  assert(Encode(mine, theirs, "test", bytes) == 3 && Decode(View(bytes), "test", decoded));
  assert(decoded.uses.size() == 3);
  chosen = Select({}, decoded, 6);
  assert(chosen.size() == 1 && chosen[0]->vertex == a.vertex);

  // Common programs are counted once per stage.
  theirs.uses = {{5, 1}, {5, 1}, {6, 0}, {7, 0}, {5, 2}, {6, 2}, {7, 2}};
  chosen = SelectCommon(theirs, 2);
  assert(chosen.size() == 2 && chosen[0]->vertex == a.vertex && chosen[1]->vertex == c.vertex);
  assert(SelectCommon(theirs, 4).empty());

  // Keys follow their program; those of another generator are dropped.
  List now = Programs({b}), before = Programs({a, b, c});
  now.generator = before.generator = 5;
  now.keys.push_back({.key = 1, .program = 0, .constant_count = 2, .constants = {7, 8}});
  before.keys.push_back({.key = 2, .program = 2});
  before.keys.push_back({.key = 1, .program = 0});
  before.materials.push_back({9, 3, 0});
  assert(Encode(now, before, "test", bytes) == 3 && Decode(View(bytes), "test", decoded));
  assert(decoded.generator == 5 && decoded.keys.size() == 2 && decoded.materials.size() == 1);
  assert(decoded.keys[0].program == 0 && decoded.keys[0].constants[1] == 8);
  assert(decoded.programs[decoded.keys[1].program].vertex == c.vertex);
  assert(decoded.materials[0].varyings == 3);
  before.generator = 4;
  assert(Encode(now, before, "test", bytes) == 3 && Decode(View(bytes), "test", decoded));
  assert(decoded.keys.size() == 1 && decoded.materials.empty());

  // A full cache keeps the front of the list.
  std::vector<std::string> texts;
  for (unsigned i = 0; i < kMaxPrograms + 20; ++i) texts.push_back("v" + std::to_string(i));
  std::vector<Entry> many;
  for (const auto& text : texts) many.push_back({text, "fragment", 1, {}});
  assert(Encode(Programs({c}), Programs(many), "test", bytes) == kMaxPrograms);
  assert(Decode(View(bytes), "test", decoded) && decoded.programs.size() == kMaxPrograms);
  assert(decoded.programs[0].vertex == c.vertex && decoded.programs[1].vertex == "v0");

  std::vector<std::string> large;
  for (unsigned i = 0; i < 220; ++i) {
    large.push_back(std::to_string(i));
    large.back().resize(kMaxStage, 'a');
  }
  many.clear();
  for (const auto& text : large) many.push_back({text, "fragment", 1, {}});
  assert(Encode(Programs(many), {}, "test", bytes) == 190);
  assert(bytes.size() <= kMaxBytes && Decode(View(bytes), "test", decoded));
  large[0][10] = '\0';
  assert(Encode(Programs({many[0]}), Programs({}), "test", bytes) == 0);
  assert(!Decode(View(bytes), "test", decoded));
}

void TestStallBatch() {
  using namespace ctr::stall;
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
  assert(ctr::gpu::BuildHudVertices("", "", false, buf, 96) == 0);
  const int verts = ctr::gpu::BuildHudVertices("20.0 FPS  50MS", "", false,
                                                 buf, 96);
  // 1 backdrop quad + 11 non-space glyphs ("20.0", "FPS", "50MS") = 12 * 6 = 72.
  assert(verts == 72);
  const int capped = ctr::gpu::BuildHudVertices(
      "20.0 FPS 50MS D:90 V:21K", "CMD:11 SWP:8 CPU:89%", true, buf,
      10);
  assert(capped == 60);
  assert(ctr::gpu::HudGlyphCell('A') == 11);
  assert(ctr::gpu::HudGlyphCell('z') == 36);
  assert(ctr::gpu::HudGlyphCell('+') == 42);
  assert(ctr::gpu::HudGlyphCell(' ') == -1);
}

}  // namespace

void TestStages() {
  using ctr::gpu::Stages;
  std::vector<std::uint8_t> table;
  const auto word = [&](std::uint32_t v) {
    for (int i = 0; i < 4; ++i) table.push_back(v >> 8 * i);
  };
  const auto file = [&](const char* name, std::uint32_t offset) {
    for (std::uint32_t v : {0u, 0u, offset, 0u, 1u, 0u, 0u, std::uint32_t(2 * std::strlen(name))}) word(v);
    for (; *name; ++name) table.push_back(*name), table.push_back(0);
    while (table.size() % 4) table.push_back(0);
  };
  file("WoodsStageMap1.szs", 300);
  file("WoodsStageMap2.szs", 200);
  file("TitleStageMap1.szs", 100);
  file("TitleStageSound1.szs", 50);
  file("SubTitleStageMap1.szs", 400);
  file("DemoGameOverStageMap1.szs", 500);
  std::uint8_t header[Stages::kHeader] = {};
  header[32] = table.size() & 255, header[33] = table.size() >> 8, header[36] = 16;
  Stages stages;
  assert(stages.Parse(header, table.data()) && stages.ids.size() == 4 && stages.title == 116);
  assert(stages.demo == 516);
  assert(stages.Has(316) && !stages.Has(216));
  header[32] = 40, header[33] = 0;  // ends within the first name
  assert(!Stages().Parse(header, table.data()));
}

int main() {
  TestStages();
  TestIniParser();
  TestHud();
  TestCsv();
  TestWarmup();
  TestPaletteUpload();
  TestStallBatch();
  TestHudVertices();
  return 0;
}
