#pragma once

#include <span>

namespace oot3d {

// Check under the kernel lock without consuming one-shot events.
template <class Thread, class Object>
int ReadyIndex(const Thread* thread, std::span<Object*> objects, bool all) {
  for (int i = 0; i < static_cast<int>(objects.size()); ++i) {
    if (objects[i]->ShouldWait(thread)) {
      if (all) return -1;
    } else if (!all) {
      return i;
    }
  }
  return all && !objects.empty() ? 0 : -1;
}

// Only a transition on a member of this wait set can make it ready.
template <class Thread, class Object>
bool ReadyOnChange(const Thread* thread, std::span<Object*> objects, bool all,
                   const Object* changed) {
  for (auto* object : objects) {
    if (object == changed) {
      return all ? ReadyIndex(thread, objects, true) >= 0
                 : !object->ShouldWait(thread);
    }
  }
  return false;
}

// Sleep releases the kernel lock. Another thread may close the last handle.
template <class Object>
class WaitRefs {
 public:
  explicit WaitRefs(std::span<Object*> objects) : objects_(objects) {
    for (auto* object : objects_) {
      object->AddRef();
    }
  }

  ~WaitRefs() {
    for (auto* object : objects_) {
      object->Release();
    }
  }

  WaitRefs(const WaitRefs&) = delete;
  WaitRefs& operator=(const WaitRefs&) = delete;

 private:
  std::span<Object*> objects_;
};

}  // namespace oot3d
