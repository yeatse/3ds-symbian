// Device tilt from the Symbian^3 sensor framework's accelerometer channel.
#pragma once

#include <cstdint>

namespace oot3d::motion {

// Opens the accelerometer on a thread of its own the first time; later
// calls do nothing. Without a sensor Read keeps returning false.
void Start();

// Steering roll and pitch accumulated since Start, in millidegrees (see
// TiltTracker). False until the first sample arrives.
bool Read(std::int32_t* roll_mdeg, std::int32_t* pitch_mdeg);

// Aiming sensitivity in percent from the motion_scale key; 0 keeps 100.
void Configure(int scale_percent);
int ScalePercent();

}  // namespace oot3d::motion
