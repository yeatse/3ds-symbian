#include <cassert>
#include <type_traits>

#include "hle/wait_refs.h"

struct MockObject {
  int refs = 1;
  bool blocked = false;
  bool ShouldWait(const int*) const { return blocked; }
  void AddRef() { ++refs; }
  void Release() {
    assert(refs > 0);
    --refs;
  }
};

using Refs = oot3d::WaitRefs<MockObject>;
static_assert(!std::is_copy_constructible_v<Refs>);

int main() {
  int thread = 0;
  MockObject a, b, unrelated;
  MockObject* pair[] = {&a, &b};
  const std::span<MockObject*> targets(pair);
  for (int mask = 0; mask < 4; ++mask) {
    a.blocked = mask & 1;
    b.blocked = mask & 2;
    assert(oot3d::ReadyIndex(&thread, targets, true) == (mask ? -1 : 0));
    for (auto* changed : pair) {
      assert(oot3d::ReadyOnChange(&thread, targets, true, changed) == !mask);
      assert(oot3d::ReadyOnChange(&thread, targets, false, changed) == !changed->blocked);
    }
    assert(!oot3d::ReadyOnChange(&thread, targets, false, &unrelated));
    assert(!oot3d::ReadyOnChange(&thread, targets, true, &unrelated));
    const int first = !a.blocked ? 0 : !b.blocked ? 1 : -1;
    assert(oot3d::ReadyIndex(&thread, targets, false) == first);
  }
  for (bool all : {false, true}) {
    assert(oot3d::ReadyIndex(&thread, targets.first(0), all) == -1);
  }
  MockObject* objects[] = {&a, &b, &a};
  {
    const Refs refs(objects);
    assert(a.refs == 3 && b.refs == 2);
    // Close both handles while sleeping, then wake on the original objects.
    a.Release();
    b.Release();
    assert(a.refs == 2 && b.refs == 1);
  }
  assert(a.refs == 0 && b.refs == 0);
  const Refs empty(std::span<MockObject*>{});
}
