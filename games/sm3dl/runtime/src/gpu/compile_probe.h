// An experiment for the 808: does compiling in a second thread with a shared
// context hold up the drawing in the first one?
#pragma once

#include <functional>

#include "gpu/program_warmup.h"

namespace ctr::gpu {

// A value of -1 asks for the graphics memory in use instead.
using ProbeLog = std::function<void(const char* what, int value)>;

// Builds the programs of `entries`, half of them here and half in the worker,
// and deletes them again.
void ProbeBackgroundCompile(const warmup::Entry* entries, int count, const ProbeLog& log);

}  // namespace ctr::gpu
