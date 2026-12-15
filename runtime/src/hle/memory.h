#pragma once

#include <e32std.h>

#include <cstdint>

namespace oot3d {

void InitMemory();

std::uint32_t LinearBase();

// Host address standing in for a fixed 3DS region (patch_format.h Region).
std::uint32_t RegionBase(TInt region);

// Commits [addr, addr + size) inside a region window; the range must lie in
// one window and be page aligned. Fatal on failure.
void CommitWindow(std::uint32_t addr, std::uint32_t size);

// Committed bytes of the application heap and of linear memory.
std::uint32_t HeapSize();
std::uint32_t LinearSize();

// Heap and linear memory handed out so far, in bytes.
std::uint32_t CommittedMemory();

// r points at the SVC frame's r0-r12.
void ControlMemory(std::uint32_t* r);

}  // namespace oot3d
