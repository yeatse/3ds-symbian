// Diagnostic (cmd_stats=3): how often consecutive draws differ only in vertex
// and index addresses and a few uniform rows, i.e. could share one draw.
#pragma once

#include <cstdint>

namespace oot3d::gpu {

struct PicaState;

void MergeListBegin();
void MergeDraw(const PicaState& state);

}  // namespace oot3d::gpu
