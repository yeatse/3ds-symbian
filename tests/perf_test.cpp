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
  s.lut_us = 123;
  s.hash_us = 456;
  s.vbo_upload_bytes = 100;
  s.vbo_reuse_bytes = 200;
  s.pre_cmd_wait_us = 300;
  s.post_transfer_wait_us = 400;
  s.csv_write_us = 500;
  for (int i = 0; i < 4; ++i) s.vblank_gaps[i] = i + 6;
  s.merged_presents = 10;
  s.present_queue_us = 11;
  s.index_reuse = 12;
  s.list5_samples = 13;
  s.list5_elapsed_us = 14;
  s.list5_by_33ms = 15;
  s.list5_gap3_by_33ms = 16;
  s.gap3_order = 17;
  s.gap3_submit2 = 18;
  s.gap3_done2 = 19;
  s.gap3_transfer = 20;
  s.gap3_transfer2 = 21;
  s.program_hash_hits = 34;
  s.peak_check_bytes = 39;
  s.empty_presents = 44;
  s.gap_bytes = 45;
  s.presents_with_backlog = 48;
  s.deferred_commands = 49;
  s.uniform_rows = 50;
  s.saved_rows = 51;
  s.pad_mask = 52;
  s.touch_events = 53;
  s.ebo_upload_bytes = 54;
  s.ebo_reuse_bytes = 55;
  s.relay_n = 1;
  s.prefix_rows = 99;
  s.range_queries = 20;
  s.long_l2_n = 2;
  s.long_l2_wall_us = 80000;
  s.long_l2_cpu_us = 12000;
  s.focus_lost_n = 56;
  s.unfocused = 1;
  s.long_recheck = false;
  s.index_scan_bytes = 57;
  s.index_cmp_bytes = 58;
  s.group_streams = true;
  s.group_draws = 59;
  s.group_indices = 60;
  s.group_bytes = 61;
  using Peak = oot3d::gpu::DrawPeak;
  assert(s.peak.Record(Peak::Uniforms, 62, 63, 100, 164) == 64);
  assert(s.peak.Record(Peak::Draw, 4, 7, 45, 50) == 5);
  assert(s.peak.Record(Peak::Draw, 4, 7, 50, 45) == 0);
  s.long_l2_svcs = 65;
  s.long_l2_mixes = 66;
  s.long_l2_mix_us = 67;
  s.uni.cpu_us = 68;
  s.uni.draw_switch_us = 81;
  assert(CountCommas(hdr) == 198);
  assert(std::string(hdr).ends_with(
      ",focus_lost_n,unfocused,long_recheck,index_scan_bytes,index_cmp_bytes,"
      "group_streams,group_draws,group_indices,group_bytes,"
      "draw_peak_stage,draw_peak_at,draw_peak_program,draw_peak_us,"
      "long_l2_svcs,long_l2_mixes,long_l2_mix_us,"
      "uni_cpu_us,uni_switch_n,uni_switch_us,uni_switch_cpu_us,"
      "uni_c_calls,uni_c_rows,uni_c_us,uni_bone_calls,uni_bone_rows,uni_bone_us,"
      "uni_misc_calls,uni_misc_us,draw_cpu_us,draw_switch_us,"
      "idle_swaps,forced_swaps,early_swaps"));
  for (unsigned i = 0; i < 8; ++i) {
    assert(!oot3d::gpu::GroupForWindow(-1, i));
    assert(!oot3d::gpu::GroupForWindow(0, i));
    assert(oot3d::gpu::GroupForWindow(1, i));
    assert(oot3d::gpu::AbForWindow(2, i) == (i == 0 || i == 1 || i == 4 || i == 5));
    assert(oot3d::gpu::AbForWindow(1, i) && !oot3d::gpu::AbForWindow(0, i));
    assert(oot3d::gpu::GroupForWindow(2, i) ==
           (i == 1 || i == 2 || i == 5 || i == 6));
    assert(oot3d::gpu::DrawTimingForWindow(1, i) ==
           (i == 0 || i == 3 || i == 4 || i == 7));
    assert(oot3d::gpu::DrawTimingForWindow(2, i));
    assert(oot3d::gpu::LongRecheckForWindow(1, i) ==
           (i == 1 || i == 2 || i == 4 || i == 7));
    assert(!oot3d::gpu::LongRecheckForWindow(0, i));
    assert(!oot3d::gpu::LongRecheckForWindow(2, i));
  }
  unsigned dt_long_counts[4] = {};
  for (unsigned i = 0; i < 8; ++i) {
    const unsigned idx =
        (oot3d::gpu::DrawTimingForWindow(1, i) ? 2u : 0u) |
        (oot3d::gpu::LongRecheckForWindow(1, i) ? 1u : 0u);
    ++dt_long_counts[idx];
  }
  for (unsigned c : dt_long_counts) assert(c == 2);
  s.late5.First(100, 130, 160, 150, 5);
  s.late5.First(100, 99, 160, 150, 5);
  s.draw_timing = 0;
  oot3d::gpu::FormatHudLines(s, 2, l1, sizeof(l1), l2, sizeof(l2));
  assert(std::string(l2).find("DRW:-- TX:--") != std::string::npos);
  s.late5.Add({22, 23, 24, 25, 1, 30, 31, {1, 2, 3, 4, 5, 6}, 35, 36, 40, 41, 46});
  s.other5 = {26, 27, 28, 29, 2, 32, 33, {7, 8, 9, 10, 11, 12}, 37, 38, 42, 43, 47};
  s.other5.First(100, 150, 155, 140, 6);
  const std::uint64_t starts[] = {11, 14, 17, 20};
  const std::uint64_t ends[] = {13, 16, 19, 22};
  s.late_prefix.Record(10, 18, starts, ends);
  s.late_prefix.Record(12, 25, starts, ends);
  s.other_prefix.Record(10, 10, starts, ends);
  s.other_prefix.Record(10, 25, starts, ends);
  auto sum = s.late_prefix;
  sum.Add(s.other_prefix);
  assert(sum.samples == 3 && sum.first_us == 2 && sum.idle_us == 8);
  assert(sum.run_us[2] == 3 && sum.run_us[3] == 2);
  for (int i = 0; i < 5; ++i) s.after_list_us[i] = i + 1;
  char row[2048]{};
  const int n = oot3d::gpu::FormatPerfCsvRow(s, row, sizeof(row));
  assert(n > 0);
  assert(row[n - 1] == '\n');
  assert(std::string(row).ends_with(",123,456,100,200,300,400,0,500,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,1,1,2,2,1,0,2,2,1,2,2,2,2,6,1,30,31,2,32,33,34,1,2,3,4,5,6,7,8,9,10,11,12,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,0,54,55,-1,2,80000,12000,99,20,1,0,0,1,30,30,1,20,5,1,50,5,0,0,6,56,1,0,57,58,1,59,60,61,2,62,63,64,65,66,67,68,0,0,0,0,0,0,0,0,0,0,0,0,81,0,0,0\n"));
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
