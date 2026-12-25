# Ocarina of Time 3D

`CTR-P-AQEW`, the Chinese text version. Community notes are about the American or
European version; their offsets do not fit.

| | |
| --- | --- |
| Program ID, UID | `000400000008F900`, `0xE56EBA06` |
| CIA SHA-256 | `e508da6692fe1856f13721ea5f8cf6386f988f1c747319434811c5834dfd2ddc` |
| `code.bin` SHA-256 | `a81f237b97cbf2db8d891915699cf4c5d11dcbf1e937dc1c0d5aae564994f9d4` |
| Emulator | `~/Developer/oot3d-local/m4-phone-1212/desktop`, port 18767 |
| Phone logs and releases | `~/Developer/oot3d-local/m4-phone-1212/full04NN/` |

Addresses, the relocation audit and engine functions are in
[reverse engineering](docs/reverse-engineering.md).

## State

Playable on the 808, with sound, saves and tilt aiming. Current version: 0.4.117.

- Not checked on the phone: whether 0.4.117 is faster without the regular memory
  query, and stutter since 0.4.102 on a fixed route.
- 0.4.90 and 0.4.95 each reported error 1285 once after about four minutes, with
  half of the graphics memory free. The cause is unknown. The caches for programs
  and textures have no limit over a long session.
- Smooth skinning with four bones that are all in use is not simplified.

## What is special

- Five command lists per picture, almost all draws in the second.
- **Sheikah Stone movies.** The player thread polls from the moment the selection
  menu opens. The process drops to priority 350 for as long as the game holds the
  Y2R driver. Do not remove that: 0.4.112 froze the phone without it.
- Rigid and smooth skinning, fog tables, lighting terms that are zero and combiner
  stages without effect are recognized while translating (`draw_specialization`,
  `vshader_trans`, `tev_shader_gen`). The signatures are hashes of this game's
  shaders.
- `programs.bin` in the private directory is a list of the 16 slowest programs of
  the last session, used at the next start. Another version starts a new one.

## Performance

Frames per second on the 808:

| Version | Tree house | Platform outside | Village | Main change |
| --- | ---: | ---: | ---: | --- |
| 0.4.19 | 18.2 | 14.0 | | First measured |
| 0.4.26 | 30.1 | 26.3 | | Thread priority, page tracking |
| 0.4.45 | 30.0 | 29.0 | 20–25 | Constants, vertex buffers |
| 0.4.79 | 30.0 | 30.0 | 27.6 | VBlank waits up to 3 ms, mixer |

Swimming at the entrance of the Water Temple is heavier: 24.7 in 0.4.79, 27.4 with
culling in 0.4.86. Routes differ a little between versions.

In the village a picture takes 12 ms of the main thread, then 22 ms of the GPU
thread, and 10 ms in which only the mixer runs. Of the GPU thread's 15.4 ms of CPU
time, 5 are in the driver and 3 in reading commands, mostly cache misses.

**Standard route:** load save 1, 20 seconds in the tree house, 40 on the platform,
60 through the village, then Quit game.

**On the desktop:** after waking up, `down` to leave the bed, `right` past the
workbench, `up` through the bright door, `5` through Saria's dialogue.
