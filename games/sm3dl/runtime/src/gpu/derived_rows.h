// Uniform rows a specialized vertex program reads that the guest never wrote:
// products of the guest's own rows. Vertex programs send a position through a
// chain of matrices; multiplying those once per draw leaves one dot product
// per output component for each vertex.
#pragma once

#include <cstdint>
#include <vector>

#include "gpu/vshader_trans.h"

namespace sm3dl::gpu {

struct DerivedRows {
  static constexpr std::uint32_t kMaxRows = 24, kMaxSteps = 128;

  // Operands: a uniform lane (4 * row + component), a component of the vertex
  // input, the constant 1, or the result of an earlier step.
  static constexpr std::uint16_t kInput = 4 * kFloatUniforms, kOne = kInput + 3,
                                 kStep = kOne + 1;

  struct Term {
    std::uint16_t x, k;  // x times the constant k; only x may vary by vertex
    float sign;
  };

  // A sum of products. With an input vector (x, y, z) each result is
  // a * x + b * y + c * z + d, stored as {a, b, c, d}.
  struct Step {
    std::uint8_t terms;
    std::int8_t row;  // row that receives the result, or -1
    std::uint8_t lead = 0;    // terms from the first that are alike:
    bool of_steps = false;    // guest lanes times steps, or times the input
  };

  // Nearly every step is a row of a guest matrix, times the input or times
  // earlier steps, and then a translation. Only the latter needs a look at its
  // operands in each evaluation.
  static void FindLead(const Term* terms, Step* step) {
    step->of_steps = step->terms && terms->x >= kStep;
    while (step->lead < step->terms) {
      const Term& t = terms[step->lead];
      if (t.k >= kInput || t.sign != 1 ||
          (step->of_steps ? t.x < kStep : t.x < kInput || t.x >= kStep)) {
        break;
      }
      ++step->lead;
    }
  }

  std::vector<Term> terms;
  std::vector<Step> steps;
  std::vector<std::uint8_t> sources;  // guest rows the terms read
  std::uint32_t count = 0;            // rows

  // The rows for the current registers, evaluated once per change. `version`
  // counts the evaluations.
  mutable float rows[kMaxRows][4];
  mutable std::uint32_t stamp = 0, version = 0;

  void Update(const float (*uniforms)[4], const std::uint32_t* versions) const {
    const auto now = Stamp(versions);
    if (version && now == stamp) return;
    stamp = now;
    ++version;
    Evaluate(uniforms, rows);
  }

  // Changes whenever a source row was written. Versions only count up.
  std::uint32_t Stamp(const std::uint32_t* versions) const {
    std::uint32_t sum = 0;
    for (const auto row : sources) {
      sum += versions[row];
    }
    return sum;
  }

  void Evaluate(const float (*uniforms)[4], float (*out)[4]) const {
    float values[kMaxSteps][4];
    const float* const lanes = uniforms[0];
    const Term* t = terms.data();
    float* v = values[0];
    for (const Step& step : steps) {
      const Term* const lead = t + step.lead;
      const Term* const end = t + step.terms;
      float a = 0, b = 0, c = 0, d = 0;
      if (step.of_steps) {
        for (; t != lead; ++t) {
          const float* x = values[t->x - kStep];
          const float k = lanes[t->k];
          a += k * x[0], b += k * x[1], c += k * x[2], d += k * x[3];
        }
      }
      v[0] = a, v[1] = b, v[2] = c, v[3] = d;
      for (; t != lead; ++t) v[t->x - kInput] += lanes[t->k];
      for (; t != end; ++t) {
        float k = t->sign;
        if (t->k < kInput) {
          k *= lanes[t->k];
        } else if (t->k >= kStep) {
          k *= values[t->k - kStep][3];
        }
        if (t->x >= kStep) {
          const float* x = values[t->x - kStep];
          for (int i = 0; i < 4; ++i) v[i] += k * x[i];
        } else if (t->x < kInput) {
          v[3] += k * lanes[t->x];
        } else {
          v[t->x - kInput] += k;
        }
      }
      if (step.row >= 0) {
        float* r = out[step.row];
        r[0] = v[0], r[1] = v[1], r[2] = v[2], r[3] = v[3];
      }
      v += 4;
    }
  }
};

}  // namespace sm3dl::gpu
