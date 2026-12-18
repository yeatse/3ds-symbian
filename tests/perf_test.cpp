#include <cassert>
#include <cstring>
#include <string>

#include "config_parse.h"
#include "gpu/perf_format.h"
#include "gpu/perf_hud_layout.h"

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

  c.skipped_frames = 7;
  oot3d::gpu::FormatHudLines(s, 1, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "20.0 FPS  50MS SKIP:7");
  oot3d::gpu::FormatHudLines(s, 2, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "20.0 FPS 50MS D:90 V:250 SKIP:7");
  c.skipped_frames = 0;

  s.sec_ms = 0;
  s.frames = 0;
  oot3d::gpu::FormatHudLines(s, 1, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "0.0 FPS  0MS");

  s.draw_timing = false;
  oot3d::gpu::FormatHudLines(s, 2, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l2).find("DRW:-- TX:--") != std::string::npos);
  for (unsigned i = 0; i < 8; ++i) {
    assert(oot3d::gpu::DrawTimingForWindow(1, i) ==
           (i == 0 || i == 3 || i == 4 || i == 7));
    assert(oot3d::gpu::DrawTimingForWindow(2, i));
  }
}

void TestCsv() {
  oot3d::gpu::PerfWindow s;
  s.sec_ms = 1000;
  s.frames = 25;
  s.counters.cmd_lists = 1;
  s.counters.draw_us = 2;
  s.shared.svcs = 3;
  s.gauges.unfocused = 4;
  oot3d::gpu::PerfCounters sum;
  sum.Add(s.counters);
  sum.Add(s.counters);
  assert(sum.cmd_lists == 2 && sum.draw_us == 4);

  const std::string header = oot3d::gpu::PerfCsvHeader();
  assert(header.starts_with("uptime_ms,sec_ms,frames,fps,draw_timing,"));
  assert(header.find(",uniform_cpu_us,culled_outside,culled_small,cull_untested,cull_cpu_us,svcs,") != std::string::npos);
  assert(header.ends_with(",unfocused,cull_px\n"));
  char row[oot3d::gpu::kPerfCsvRowMax];
  const int n = oot3d::gpu::FormatPerfCsvRow(s, row, sizeof(row));
  assert(n > 0 && row[n - 1] == '\n' && !row[n]);
  const std::string text = row;
  assert(text.starts_with("0,1000,25,25.0,1,-1,-1,-1,-1,-1,1,0,"));
  assert(text.find(",2,0,0,0,0,0,0,0,3,") != std::string::npos && text.ends_with(",4,0\n"));
  assert(CountCommas(header.c_str()) == CountCommas(row));
  assert(!oot3d::gpu::FormatPerfCsvRow(s, row, 64));
  // Every column at its widest still fits the runtime's buffer.
  s.uptime_ms = s.frames = ~0u;
  std::memset(&s.counters, 0xFF, sizeof(s.counters));
  std::memset(&s.shared, 0xFF, sizeof(s.shared));
  std::memset(&s.gauges, 0xFF, sizeof(s.gauges));
  assert(oot3d::gpu::FormatPerfCsvRow(s, row, sizeof(row)) > 0);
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
  TestHudVertices();
  return 0;
}
