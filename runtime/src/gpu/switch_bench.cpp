// switch_bench=1 measures what a GLES program switch costs on this driver;
// switch_bench=2 measures what one draw costs by vertex count, shader length
// and screen coverage, and whether the CPU idles while the driver finishes.
// Both use synthetic programs sized like the game's and run before the game
// starts. Results go to E:\oot3d\switch_bench.csv and the debug log.
#include "gpu/switch_bench.h"

#include <GLES2/gl2.h>
#include <e32debug.h>
#include <f32file.h>

#include <cstdio>
#include <cstring>
#include <utility>
#include <string>
#include <vector>

#include "gpu/perf_stats.h"
#include "runtime.h"

namespace oot3d::gpu {

namespace {

int gMode = 0;

// Lowest-priority spinner: its progress while the GPU thread waits shows how
// much of the wait left the CPU idle.
volatile uint32_t gSpin = 0;
volatile bool gSpinStop = false;

TInt SpinMain(TAny*) {
  while (!gSpinStop) gSpin = gSpin + 1;
  return KErrNone;
}

constexpr int kDraws = 200;   // draws per timed round
constexpr int kRounds = 6;    // rounds per case, cases interleaved

struct Spec {
  int rows;    // active uniform rows (c[rows])
  int vs_ops;  // dependent multiply-adds in the vertex shader
  int fs_ops;  // extra arithmetic in the fragment shader
  int dead_ops = 0;  // multiply-adds behind a uniform branch never taken
};

std::string VertexSource(const Spec& s) {
  std::string v = "attribute vec4 a_pos;\nuniform vec4 c[" + std::to_string(s.rows) +
                  "];\nvarying vec4 v_col;\nvoid main() {\n  vec4 acc = a_pos;\n";
  for (int i = 0; i < s.vs_ops; ++i) {
    v += "  acc = acc * c[" + std::to_string(i % s.rows) + "] + c[" +
         std::to_string((i * 7 + 3) % s.rows) + "];\n";
  }
  if (s.dead_ops) {
    v += "  if (c[0].w > 1000.0) {\n";
    for (int i = 0; i < s.dead_ops; ++i) {
      v += "    acc = acc * c[" + std::to_string((i * 5 + 1) % s.rows) + "] + c[" +
           std::to_string((i * 3 + 2) % s.rows) + "];\n";
    }
    v += "  }\n";
  }
  // Keep the whole array active whatever the op count.
  v += "  acc += c[" + std::to_string(s.rows - 1) + "];\n";
  v += "  gl_Position = vec4(a_pos.xy, 0.0, 1.0) + acc * 1e-30;\n  v_col = acc;\n}\n";
  return v;
}

std::string FragmentSource(const Spec& s) {
  std::string f =
      "precision mediump float;\nvarying vec4 v_col;\nuniform sampler2D t;\n"
      "void main() {\n  vec4 x = texture2D(t, v_col.xy) * v_col;\n";
  for (int i = 0; i < s.fs_ops; ++i) {
    f += "  x = x * x.wzyx + vec4(" + std::to_string(i + 1) + ".0 / 64.0);\n";
  }
  f += "  gl_FragColor = x;\n}\n";
  return f;
}

GLuint Compile(GLenum type, const std::string& source) {
  const GLuint shader = glCreateShader(type);
  const char* text = source.c_str();
  glShaderSource(shader, 1, &text, nullptr);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[256] = {};
    glGetShaderInfoLog(shader, sizeof(log) - 1, nullptr, log);
    RDebug::Printf("OOT3D switch bench shader: %s", log);
    Fatal("switch bench shader compile", type);
  }
  return shader;
}

struct Prog {
  GLuint id = 0;
  GLint c = -1;
};

Prog Link(const Spec& s) {
  Prog p;
  p.id = glCreateProgram();
  const GLuint vs = Compile(GL_VERTEX_SHADER, VertexSource(s));
  const GLuint fs = Compile(GL_FRAGMENT_SHADER, FragmentSource(s));
  glAttachShader(p.id, vs);
  glAttachShader(p.id, fs);
  glBindAttribLocation(p.id, 0, "a_pos");
  glLinkProgram(p.id);
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLint ok = 0;
  glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
  if (!ok) Fatal("switch bench link", s.rows);
  p.c = glGetUniformLocation(p.id, "c");
  glUseProgram(p.id);
  glUniform1i(glGetUniformLocation(p.id, "t"), 0);
  if (p.c < 0) Fatal("switch bench uniform location", s.rows);
  return p;
}

enum Flags : unsigned {
  kNoUniform = 1,    // skip glUniform
  kNoDraw = 2,       // draw only at the end of the round
  kToggleBlend = 4,  // flip GL_BLEND every draw
  kBlend = 8,        // blending on for the whole round
  kToggleAttrib = 16,  // alternate float and short positions every draw
};

// Geometry: one tiny triangle, many tiny triangles inside one tile, or two
// triangles covering the whole target.
enum Geometry { kTiny3, kTiny300, kTiny3000, kFull };
constexpr int kGeometryVerts[] = {3, 300, 3000, 6};

struct Case {
  const char* name;
  std::vector<int> programs;  // indices into the program pool, used round-robin
  int rows;                   // rows uploaded per draw
  unsigned flags;
  Geometry geometry = kTiny3;
};

struct Result {
  uint64_t uniform_us = 0, draw_us = 0, use_us = 0, loop_us = 0, finish_us = 0;
  int64_t cpu_us = 0;
  uint32_t spin = 0;
};

}  // namespace

void SetSwitchBench(int mode) { gMode = mode; }
bool SwitchBenchEnabled() { return gMode == 1 || gMode == 2; }

void RunSwitchBench() {
  RDebug::Printf("OOT3D switch bench start mode=%d", gMode);
  // Program pool: 0-1 medium (like most game programs), then variations.
  const Spec kMedium{32, 40, 8};
  std::vector<Spec> specs = {kMedium, kMedium,                 // 0, 1
                             {96, 40, 8}, {96, 40, 8},         // 2, 3: 96 rows
                             {16, 40, 8}, {16, 40, 8},         // 4, 5: 16 rows
                             {32, 8, 8}, {32, 8, 8},           // 6, 7: short VS
                             {32, 100, 8}, {32, 100, 8},       // 8, 9: long VS
                             {32, 40, 40}, {32, 40, 40}};      // 10, 11: long FS
  for (int i = 0; i < 23; ++i) specs.push_back(kMedium);      // 12..34
  specs.push_back({32, 8, 8, 100});                            // 35: long but mostly dead
  std::vector<Prog> pool;
  for (const auto& s : specs) pool.push_back(Link(s));

  std::vector<int> cycle25 = {0, 1};
  for (int i = 12; i < 35; ++i) cycle25.push_back(i);
  const std::vector<Case> switch_cases = {
      {"same", {0}, 16, 0},
      {"alt", {0, 1}, 16, 0},
      {"alt_nouni", {0, 1}, 16, kNoUniform},
      {"alt_1row", {0, 1}, 1, 0},
      {"alt_rows96", {2, 3}, 16, 0},
      {"alt_rows16", {4, 5}, 16, 0},
      {"alt_vs8", {6, 7}, 16, 0},
      {"alt_vs100", {8, 9}, 16, 0},
      {"alt_fs40", {10, 11}, 16, 0},
      {"cycle25", cycle25, 16, 0},
      {"alt_nodraw", {0, 1}, 16, kNoDraw},
      {"same_blendtoggle", {0}, 16, kToggleBlend},
      {"same_attrtoggle", {0}, 16, kToggleAttrib},
      {"alt_blend", {0, 1}, 16, kBlend},
  };
  const std::vector<Case> draw_cases = {
      {"vs8_v3", {6}, 16, 0, kTiny3},
      {"vs40_v3", {0}, 16, 0, kTiny3},
      {"vs100_v3", {8}, 16, 0, kTiny3},
      {"dead100_v3", {35}, 16, 0, kTiny3},
      {"vs40_v300", {0}, 16, 0, kTiny300},
      {"vs40_v3000", {0}, 16, 0, kTiny3000},
      {"vs8_v3000", {6}, 16, 0, kTiny3000},
      {"vs100_v3000", {8}, 16, 0, kTiny3000},
      {"vs40_full", {0}, 16, 0, kFull},
      {"vs100_full", {8}, 16, 0, kFull},
      {"vs40_v3_nouni", {0}, 16, kNoUniform, kTiny3},
      {"alt40_v3", {0, 1}, 16, 0, kTiny3},
  };
  const auto& cases = gMode == 2 ? draw_cases : switch_cases;
  // Mode 2 uses a target of 8 x 4 tiles so coverage matters.
  const int width = gMode == 2 ? 512 : 64, height = gMode == 2 ? 256 : 64;

  // Offscreen target, two position buffers (float and short), and geometry.
  GLuint tex = 0, fbo = 0, color = 0, vbo[2] = {}, shapes[4] = {};
  glGenTextures(1, &color);
  glBindTexture(GL_TEXTURE_2D, color);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    Fatal("switch bench framebuffer", 0);
  glViewport(0, 0, width, height);
  const GLubyte texels[16 * 4] = {255, 255, 255, 255};
  glGenTextures(1, &tex);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  const GLfloat floats[] = {-1, -1, 0, 1, -0.9f, -1, 0, 1, -1, -0.9f, 0, 1};
  const GLshort shorts[] = {-1, -1, 0, 1, 0, -1, 0, 1, -1, 0, 0, 1};
  glGenBuffers(2, vbo);
  glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
  glBufferData(GL_ARRAY_BUFFER, sizeof(floats), floats, GL_STATIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, vbo[1]);
  glBufferData(GL_ARRAY_BUFFER, sizeof(shorts), shorts, GL_STATIC_DRAW);
  glGenBuffers(4, shapes);
  for (int g = 0; g < 4; ++g) {
    std::vector<GLfloat> v;
    if (g == kFull) {
      const GLfloat quad[] = {-1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1,
                              1, -1, 0, 1, 1, 1, 0, 1, -1, 1, 0, 1};
      v.assign(quad, quad + 24);
    } else {
      // Tiny triangles packed into the bottom-left tile.
      for (int t = 0; t < kGeometryVerts[g] / 3; ++t) {
        const GLfloat x = -1 + 0.002f * (t % 50), y = -1 + 0.002f * (t / 50 % 50);
        const GLfloat tri[] = {x, y, 0, 1, x + 0.01f, y, 0, 1, x, y + 0.01f, 0, 1};
        v.insert(v.end(), tri, tri + 12);
      }
    }
    glBindBuffer(GL_ARRAY_BUFFER, shapes[g]);
    glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(GLfloat), v.data(), GL_STATIC_DRAW);
  }
  auto float_attrib = [&] {
    glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, nullptr);
  };
  auto shape_attrib = [&](Geometry g) {
    glBindBuffer(GL_ARRAY_BUFFER, shapes[g]);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, nullptr);
  };
  auto short_attrib = [&] {
    glBindBuffer(GL_ARRAY_BUFFER, vbo[1]);
    glVertexAttribPointer(0, 4, GL_SHORT, GL_FALSE, 0, nullptr);
  };
  glEnableVertexAttribArray(0);
  float_attrib();
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_SCISSOR_TEST);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

  GLfloat data[96][4];
  for (int r = 0; r < 96; ++r)
    for (int k = 0; k < 4; ++k) data[r][k] = 1.0f + 0.001f * (r + k);

  RFs fs;
  RFile file;
  _LIT(KReport, "E:\\oot3d\\switch_bench.csv");
  if (fs.Connect() || file.Replace(fs, KReport, EFileWrite)) Fatal("switch bench report open", 0);
  auto write = [&](const char* s) {
    if (file.Write(TPtrC8(reinterpret_cast<const TUint8*>(s), std::strlen(s))))
      Fatal("switch bench report write", 0);
  };
  write("case,round,draws,switches,uniform_us,draw_us,use_us,loop_us,finish_us,cpu_us,"
        "verts,spin,spin_per_ms\r\n");

  // Spinner calibration: progress per millisecond while this thread sleeps.
  RThread spinner;
  _LIT(KSpin, "oot3d-spin");
  if (spinner.Create(KSpin, SpinMain, 0x1000, nullptr, nullptr) != KErrNone)
    Fatal("switch bench spinner", 0);
  spinner.SetPriority(EPriorityAbsoluteVeryLow);
  spinner.Resume();
  User::After(100000);
  uint32_t spin0 = gSpin;
  uint64_t cal0 = PerfNowUs();
  User::After(300000);
  const uint32_t spin_per_ms =
      uint32_t((gSpin - spin0) * 1000ull / ((PerfNowUs() - cal0) ? PerfNowUs() - cal0 : 1));
  RDebug::Printf("OOT3D switch bench spinner %u per ms", spin_per_ms);

  // Warm up every program once so first-use costs stay out of the rounds.
  for (const auto& p : pool) {
    glUseProgram(p.id);
    glUniform4fv(p.c, 16, &data[0][0]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
  glFinish();

  std::vector<std::vector<uint64_t>> per_draw(cases.size());
  uint32_t serial = 0;
  for (int round = 0; round < kRounds; ++round) {
    for (size_t n = 0; n < cases.size(); ++n) {
      // Rotate the order each round so drift spreads over all cases.
      const size_t ci = (n + round * 5) % cases.size();
      const Case& c = cases[ci];
      Result r;
      uint32_t switches = 0;
      GLuint bound = 0;
      if (c.flags & kBlend) glEnable(GL_BLEND);
      if (gMode == 2) shape_attrib(c.geometry);
      glFinish();
      const uint32_t spin_start = gSpin;
      const int64_t cpu0 = PerfGpuCpuUs();
      const uint64_t t0 = PerfNowUs();
      for (int i = 0; i < kDraws; ++i) {
        const Prog& p = pool[c.programs[i % c.programs.size()]];
        uint64_t t = PerfNowUs();
        if (p.id != bound) {
          glUseProgram(p.id);
          bound = p.id;
          ++switches;
        }
        uint64_t u = PerfNowUs();
        r.use_us += u - t;
        if (c.flags & kToggleBlend) (i & 1) ? glEnable(GL_BLEND) : glDisable(GL_BLEND);
        if (c.flags & kToggleAttrib) (i & 1) ? short_attrib() : float_attrib();
        if (!(c.flags & kNoUniform)) {
          data[0][0] = 1.0f + 1e-6f * float(++serial & 1023);
          glUniform4fv(p.c, c.rows, &data[0][0]);
        }
        t = PerfNowUs();
        r.uniform_us += t - u;
        if (!(c.flags & kNoDraw) || i == kDraws - 1)
          glDrawArrays(GL_TRIANGLES, 0, kGeometryVerts[c.geometry]);
        r.draw_us += PerfNowUs() - t;
      }
      const uint64_t t1 = PerfNowUs();
      glFinish();
      const uint64_t t2 = PerfNowUs();
      const int64_t cpu1 = PerfGpuCpuUs();
      r.spin = gSpin - spin_start;
      r.loop_us = t1 - t0;
      r.finish_us = t2 - t1;
      r.cpu_us = cpu0 >= 0 && cpu1 >= cpu0 ? cpu1 - cpu0 : -1;
      glDisable(GL_BLEND);
      float_attrib();
      char row[256];
      std::snprintf(row, sizeof(row), "%s,%d,%d,%u,%llu,%llu,%llu,%llu,%llu,%lld,%d,%u,%u\r\n",
                    c.name, round, kDraws, switches, (unsigned long long)r.uniform_us,
                    (unsigned long long)r.draw_us, (unsigned long long)r.use_us,
                    (unsigned long long)r.loop_us, (unsigned long long)r.finish_us,
                    (long long)r.cpu_us, kGeometryVerts[c.geometry], r.spin, spin_per_ms);
      write(row);
      per_draw[ci].push_back((r.loop_us + r.finish_us) * 1000 / kDraws);
    }
  }
  for (size_t ci = 0; ci < cases.size(); ++ci) {
    auto v = per_draw[ci];
    // Insertion sort: the SDK's libc++ has no std::sort for 64-bit keys.
    for (size_t i = 1; i < v.size(); ++i)
      for (size_t j = i; j && v[j - 1] > v[j]; --j) std::swap(v[j - 1], v[j]);
    RDebug::Printf("OOT3D switch bench %s median %u ns/draw", cases[ci].name,
                   unsigned(v[v.size() / 2]));
  }
  file.Close();
  fs.Close();
  gSpinStop = true;
  TRequestStatus stopped;
  spinner.Logon(stopped);
  User::WaitForRequest(stopped);
  spinner.Close();

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glDisableVertexAttribArray(0);
  glUseProgram(0);
  for (const auto& p : pool) glDeleteProgram(p.id);
  glDeleteBuffers(2, vbo);
  glDeleteBuffers(4, shapes);
  glDeleteFramebuffers(1, &fbo);
  const GLuint textures[] = {tex, color};
  glDeleteTextures(2, textures);
  if (glGetError() != GL_NO_ERROR) Fatal("switch bench GL error", 0);
  RDebug::Printf("OOT3D switch bench done");
}

}  // namespace oot3d::gpu
