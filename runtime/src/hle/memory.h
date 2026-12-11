#pragma once

#include <cstdint>

namespace oot3d {

void InitMemory();

std::uint32_t LinearBase();

// Host address standing in for the guest's 0x08000000.
std::uint32_t HeapBase();

// Heap and linear memory handed out so far, in bytes.
std::uint32_t CommittedMemory();

// r points at the SVC frame's r0-r12.
void ControlMemory(std::uint32_t* r);

}  // namespace oot3d
