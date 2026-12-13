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

void TestHudAndCsvFormatting() {
  oot3d::gpu::PerfWindowSummary s;
  s.sec_ms = 1000;
  s.uptime_ms = 5000;
  s.frames = 20;
  s.draws = 1800;
  s.verts = 420000;
  s.cmd_us = 220000;
  s.draw_us = 100000;
  s.tex_us = 40000;
  s.swap_us = 160000;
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
  s.verts = 5000;  // 250/frame (<1K)
  oot3d::gpu::FormatHudLines(s, 2, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "20.0 FPS 50MS D:90 V:250");
  assert(std::string(l2) == "CMD:11 DRW:5 TX:2 SWP:8 CPU:--");

  s.sec_ms = 0;
  s.frames = 0;
  oot3d::gpu::FormatHudLines(s, 1, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l1) == "0.0 FPS  0MS");

  const char* hdr = oot3d::gpu::PerfCsvHeader();
  char row[512]{};
  const int n = oot3d::gpu::FormatPerfCsvRow(s, row, sizeof(row));
  assert(n > 0);
  assert(row[n - 1] == '\n');
  assert(CountCommas(hdr) == CountCommas(row));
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
  TestHudAndCsvFormatting();
  TestHudVertices();
  return 0;
}
