#include "motion_math.h"

#include <cassert>
#include <cmath>

using sm3dl::motion::TiltTracker;

namespace {

// Gravity reading for a landscape hold: `roll` degrees counterclockwise as
// the player sees it, screen tipped back by `back` degrees. Portrait axes:
// screen up is +x, screen right is -y, out of the screen is +z.
void Feed(TiltTracker& t, float roll, float back, int samples = 40) {
  const float r = roll / 57.2957795f, b = back / 57.2957795f;
  const float up = 1000 * std::cos(b), out = 1000 * std::sin(b);
  for (int i = 0; i < samples; ++i) {
    t.Add(up * std::cos(r), -up * std::sin(r), out);
  }
}

bool Near(float a, float b) { return std::fabs(a - b) < 0.2f; }

}  // namespace

int main() {
  TiltTracker t;
  Feed(t, 0, 35);
  assert(Near(t.Roll(), 0) && Near(t.Pitch(), 0));
  Feed(t, 10, 35);
  assert(Near(t.Roll(), 10) && Near(t.Pitch(), 0));
  Feed(t, 10, 45);
  assert(Near(t.Roll(), 10) && Near(t.Pitch(), 10));
  // Steering keeps accumulating through the wrap at 180 degrees.
  for (int roll = 20; roll <= 400; roll += 20) Feed(t, static_cast<float>(roll), 45);
  assert(Near(t.Roll(), 400));
  // Lying flat, steering is undefined and holds still.
  TiltTracker flat;
  Feed(flat, 0, 89.5f);
  const float held = flat.Roll();
  Feed(flat, 90, 89.5f);
  assert(Near(flat.Roll(), held));
}
