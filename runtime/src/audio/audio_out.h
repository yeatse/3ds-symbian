// Plays the DSP final mix through CMMFDevSound on its own thread (SPEC M4
// task 1). Audio is optional: when DevSound fails the reason is logged once
// and frames are dropped.
#pragma once

#include <cstddef>
#include <cstdint>

namespace oot3d::audio {

// Starts the DevSound thread; later calls do nothing.
void StartOutput();

// Also writes the first seconds of output to E:\oot3d\audio.raw (s16 stereo
// at kSampleRate), when config.ini sets dump_audio=<seconds>.
void EnableDump(int seconds);

// Queues stereo samples at the DSP rate. Called from one producer thread.
void PushOutput(const std::int16_t (*frames)[2], std::size_t count);

}  // namespace oot3d::audio
