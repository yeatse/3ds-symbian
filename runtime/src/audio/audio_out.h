// Plays the DSP final mix through CMMFDevSound on its own thread (SPEC M4
// task 1). Audio is optional: when DevSound fails the reason is logged once
// and frames are dropped.
#pragma once

#include <cstddef>
#include <cstdint>

namespace oot3d::audio {

void VolumeKey(int direction);
void VolumeFocus(bool focused);
int VolumeIndicator();

// Also writes the first seconds of output to E:\oot3d\audio.raw (s16 stereo
// at kSampleRate), when config.ini sets dump_audio=<seconds>.
void EnableDump(int seconds);

// Called by the producer before advancing the DSP clock.
bool OutputAhead();
std::uint32_t OutputFill();
// Called at most once per device request, with the required source frame count.
using Refill = void (*)(void*, std::uint32_t);
void SetRefill(Refill refill, void* context);

// Queues stereo samples at the DSP rate. Serialized by the DSP mixer lock.
void PushOutput(const std::int16_t (*frames)[2], std::size_t count);

}  // namespace oot3d::audio
