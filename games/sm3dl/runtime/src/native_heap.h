// Storage for large or long-lived blocks, straight from the process heap.
//
// The C++ runtime's allocator gives every size class above 64 KB its own 4 MB
// page per thread, and never reserves more than one 32 MB arena. A handful of
// big blocks exhausts it, which ends the thread that allocates next.
#pragma once

#include <cstddef>
#include <new>

// Host tests and the freestanding ARM mixer test use operator new.
#if defined(__SYMBIAN32__) && !defined(SM3DL_FREESTANDING)
#define SM3DL_NATIVE_HEAP
#include <e32std.h>

#include "runtime.h"
#endif

namespace sm3dl {

inline void* NativeAllocate(std::size_t size) {
#ifdef SM3DL_NATIVE_HEAP
  void* block = User::Alloc(static_cast<TInt>(size));
  if (!block) Fatal("process heap exhausted", size);
  return block;
#else
  return ::operator new(size);
#endif
}

inline void NativeFree(void* block) {
#ifdef SM3DL_NATIVE_HEAP
  User::Free(block);
#else
  ::operator delete(block);
#endif
}

// Base of classes whose objects live there.
struct OnNativeHeap {
  static void* operator new(std::size_t size) { return NativeAllocate(size); }
  static void operator delete(void* block) { NativeFree(block); }
};

template <typename T>
struct NativeAllocator {
  using value_type = T;
  NativeAllocator() = default;
  template <typename U>
  NativeAllocator(const NativeAllocator<U>&) {}
  T* allocate(std::size_t count) {
    return static_cast<T*>(NativeAllocate(count * sizeof(T)));
  }
  void deallocate(T* block, std::size_t) { NativeFree(block); }
  bool operator==(const NativeAllocator&) const { return true; }
};

}  // namespace sm3dl
