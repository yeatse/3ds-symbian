#include "gpu/index_clusters.h"

#include <algorithm>

#include <cmath>

namespace sm3dl::gpu {
namespace {

using std::uint32_t;
using std::uint8_t;

struct Triangle {
  uint32_t index[3];
  float center[3];  // sum of the corners
};

void Split(Triangle* first, Triangle* last, std::vector<Triangle*>& leaves,
           std::vector<float>& scratch) {
  const size_t count = last - first;
  if (count > IndexClusters::kTriangles) {
    float lo[3], hi[3];
    for (int i = 0; i < 3; ++i) {
      lo[i] = hi[i] = first->center[i];
    }
    for (const auto* t = first; t != last; ++t) {
      for (int i = 0; i < 3; ++i) {
        lo[i] = std::min(lo[i], t->center[i]);
        hi[i] = std::max(hi[i], t->center[i]);
      }
    }
    int axis = 0;
    for (int i = 1; i < 3; ++i) {
      if (hi[i] - lo[i] > hi[axis] - lo[axis]) {
        axis = i;
      }
    }
    scratch.clear();
    for (const auto* t = first; t != last; ++t) {
      scratch.push_back(t->center[axis]);
    }
    const auto middle = scratch.begin() + count / 2;
    std::nth_element(scratch.begin(), middle, scratch.end());
    const float pivot = *middle;
    // Stable, to keep the vertex reuse of the original order in each cluster.
    auto* cut = std::stable_partition(
        first, last, [&](const Triangle& t) { return t.center[axis] < pivot; });
    if (cut == first || cut == last) {
      cut = first + count / 2;
    }
    Split(first, cut, leaves, scratch);
    Split(cut, last, leaves, scratch);
    return;
  }
  leaves.push_back(last);
}

void Bound(const Triangle* begin, const std::vector<Triangle*>& leaves,
           const std::vector<float>& positions,
           std::vector<IndexClusters::Box>& boxes) {
  const Triangle* t = begin;
  for (const auto* end : leaves) {
    float lo[3], hi[3];
    for (int i = 0; i < 3; ++i) {
      lo[i] = hi[i] = positions[3 * t->index[0] + i];
    }
    for (; t != end; ++t) {
      for (const uint32_t index : t->index) {
        for (int i = 0; i < 3; ++i) {
          lo[i] = std::min(lo[i], positions[3 * index + i]);
          hi[i] = std::max(hi[i], positions[3 * index + i]);
        }
      }
    }
    IndexClusters::Box box;
    for (int i = 0; i < 3; ++i) {
      box.center[i] = 0.5f * (lo[i] + hi[i]);
      // Slack for rounding here and in the plane tests.
      box.extent[i] =
          0.5005f * (hi[i] - lo[i]) + 1e-5f * std::fabs(box.center[i]);
    }
    box.end = 3 * static_cast<uint32_t>(end - begin);
    boxes.push_back(box);
  }
}

uint32_t Visible(const std::vector<IndexClusters::Box>& boxes,
                 const float planes[5][4], IndexClusters::Range* out);

float Cost(const IndexClusters::Range* ranges, uint32_t count) {
  uint32_t sum = 0;
  for (uint32_t i = 0; i < count; ++i) {
    sum += ranges[i].count;
  }
  return static_cast<float>(sum);
}

}  // namespace

void IndexClusters::Build(const uint8_t* source, uint32_t count, bool shorts,
                          const std::vector<float>& positions, bool regroup) {
  boxes.clear();
  regrouped.clear();
  indices.clear();
  std::vector<Triangle> triangles(count / 3);
  for (uint32_t n = 0; n < triangles.size(); ++n) {
    auto& t = triangles[n];
    for (int i = 0; i < 3; ++i) {
      t.center[i] = 0;
    }
    for (int k = 0; k < 3; ++k) {
      const uint32_t at = 3 * n + k;
      t.index[k] =
          shorts ? source[2 * at] | source[2 * at + 1] << 8 : source[at];
      for (int i = 0; i < 3; ++i) {
        t.center[i] += positions[3 * t.index[k] + i];
      }
    }
  }
  std::vector<Triangle*> leaves;
  for (size_t end = 0; end < triangles.size();) {
    end = std::min<size_t>(end + kTriangles, triangles.size());
    leaves.push_back(triangles.data() + end);
  }
  Bound(triangles.data(), leaves, positions, boxes);
  if (!regroup) {
    return;
  }
  leaves.clear();
  std::vector<float> scratch;
  Split(triangles.data(), triangles.data() + triangles.size(), leaves, scratch);
  Bound(triangles.data(), leaves, positions, regrouped);
  indices.reserve(count * (shorts ? 2 : 1));
  for (const auto& t : triangles) {
    for (const uint32_t index : t.index) {
      indices.push_back(static_cast<uint8_t>(index));
      if (shorts) {
        indices.push_back(static_cast<uint8_t>(index >> 8));
      }
    }
  }
}

uint32_t IndexClusters::Select(const float clip[4][4],
                               Range out[kMaxRanges]) const {
  // A cluster is outside if one of these is positive all over its box.
  float planes[5][4];
  for (int i = 0; i < 4; ++i) {
    planes[0][i] = clip[0][i] - clip[3][i];
    planes[1][i] = -clip[0][i] - clip[3][i];
    planes[2][i] = clip[1][i] - clip[3][i];
    planes[3][i] = -clip[1][i] - clip[3][i];
    planes[4][i] = -clip[3][i];
  }
  const uint32_t whole = Visible(boxes, planes, out);
  if (!whole || regrouped.empty()) {
    return whole;
  }
  Range tight[kMaxRanges];
  const uint32_t parts = Visible(regrouped, planes, tight);
  if (kRegroupedCost * Cost(tight, parts) + parts * kGap >=
      Cost(out, whole) + whole * kGap) {
    return whole;
  }
  for (uint32_t i = 0; i < parts; ++i) {
    out[i] = {boxes.back().end + tight[i].first, tight[i].count};
  }
  return parts;
}

namespace {

uint32_t Visible(const std::vector<IndexClusters::Box>& boxes,
                 const float planes[5][4], IndexClusters::Range* out) {
  constexpr uint32_t kGap = IndexClusters::kGap,
                     kMaxRanges = IndexClusters::kMaxRanges;
  uint32_t ranges = 0, begin = 0;
  uint32_t last = 0;  // plane that rejected the previous cluster
  for (const auto& box : boxes) {
    bool outside = false;
    for (uint32_t n = 0; n < 5 && !outside; ++n) {
      const uint32_t which = last + n < 5 ? last + n : last + n - 5;
      const float* p = planes[which];
      const float nearest =
          p[0] + p[1] * box.center[0] + p[2] * box.center[1] +
          p[3] * box.center[2] - std::fabs(p[1]) * box.extent[0] -
          std::fabs(p[2]) * box.extent[1] - std::fabs(p[3]) * box.extent[2];
      if (nearest > 0) {
        outside = true;
        last = which;
      }
    }
    if (!outside) {
      const uint32_t gap =
          ranges ? begin - (out[ranges - 1].first + out[ranges - 1].count) : 0;
      if (ranges && gap <= kGap) {
        out[ranges - 1].count = box.end - out[ranges - 1].first;
      } else {
        if (ranges == kMaxRanges) {
          // Close the narrowest gap, which may be the new one.
          uint32_t best = kMaxRanges - 1, width = gap;
          for (uint32_t i = 0; i + 1 < kMaxRanges; ++i) {
            const uint32_t g = out[i + 1].first - (out[i].first + out[i].count);
            if (g < width) {
              width = g, best = i;
            }
          }
          if (best == kMaxRanges - 1) {
            out[best].count = box.end - out[best].first;
            begin = box.end;
            continue;
          }
          out[best].count =
              out[best + 1].first + out[best + 1].count - out[best].first;
          for (uint32_t i = best + 1; i + 1 < kMaxRanges; ++i) {
            out[i] = out[i + 1];
          }
          --ranges;
        }
        out[ranges++] = {begin, box.end - begin};
      }
    }
    begin = box.end;
  }
  return ranges;
}

}  // namespace
}  // namespace sm3dl::gpu
