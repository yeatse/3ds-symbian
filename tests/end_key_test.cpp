#include "end_key.h"

#include <cassert>

int main() {
  oot3d::input::EndKeyPolicy p;
  // Key down and close request of one press toggle once.
  assert(p.Signal(1000));
  assert(!p.Signal(1100));
  // A later press toggles again.
  assert(p.Signal(3000));
  assert(p.Signal(3600));
  return 0;
}
