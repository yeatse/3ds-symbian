// The C++ runtime's allocator has one arena of about 32 MB and gives every size
// class above 64 KB a 4 MB page of it per thread. When the arena is used up,
// operator new ends the calling thread without a word. The linker sends its
// allocations here (--wrap in runtime.cmake). operator delete returns blocks
// that are not from the arena to the process heap by itself.
#include <e32std.h>

extern "C" void* __real_SymbianRuntimeAllocate(unsigned int size);

extern "C" void* __wrap_SymbianRuntimeAllocate(unsigned int size) {
  constexpr unsigned kLargest = 64 * 1024;
  if (size <= kLargest) {
    if (void* block = __real_SymbianRuntimeAllocate(size)) return block;
  }
  return User::Alloc(static_cast<TInt>(size));
}
