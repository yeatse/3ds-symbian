// Accelerometer samples to the two device rotations used for motion aiming.
// The 808 has no gyroscope, so aiming follows tilt: steering the phone like a
// wheel turns left and right, tipping its top back looks up. Host testable.
#pragma once

#include <cmath>

namespace oot3d::motion {

class TiltTracker {
 public:
  // One sample in the sensor's portrait axes (x right, y up, z out of the
  // screen) at any consistent scale. In the landscape hold the portrait top
  // points left: screen right is -y, screen up is +x.
  void Add(float x, float y, float z) {
    if (!primed_) {
      fx_ = x, fy_ = y, fz_ = z;
    } else {
      fx_ += kSmooth * (x - fx_);
      fy_ += kSmooth * (y - fy_);
      fz_ += kSmooth * (z - fz_);
    }
    const float u = -fy_, v = fx_, n = fz_;
    const float in_plane = std::sqrt(u * u + v * v);
    const float pitch = Degrees(std::atan2(n, in_plane));
    // Lying nearly flat, the in-screen direction of gravity is noise.
    const bool steer = in_plane > 0.25f * std::sqrt(in_plane * in_plane + n * n);
    const float roll = steer ? Degrees(std::atan2(u, v)) : last_roll_;
    if (primed_) {
      float d = roll - last_roll_;
      if (d > 180) d -= 360;
      if (d < -180) d += 360;
      roll_ += d;
      pitch_ += pitch - last_pitch_;
    }
    last_roll_ = roll;
    last_pitch_ = pitch;
    primed_ = true;
  }

  // Accumulated since the first sample, in degrees. Roll grows when the
  // phone turns counterclockwise as the player sees it; pitch grows when its
  // top tips away.
  float Roll() const { return roll_; }
  float Pitch() const { return pitch_; }

 private:
  static constexpr float kSmooth = 0.35f;
  static float Degrees(float radians) { return radians * 57.2957795f; }
  float fx_ = 0, fy_ = 0, fz_ = 0;
  float last_roll_ = 0, last_pitch_ = 0;
  float roll_ = 0, pitch_ = 0;
  bool primed_ = false;
};

}  // namespace oot3d::motion
