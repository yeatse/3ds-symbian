# Development

Everything runs on an arm64 Mac. The phone is tested by the user.

## Setup

| What | Where |
| --- | --- |
| Game files | `~/Developer/<game>-local/game/`: `code.bin`, `exheader.bin`, `romfs/`, `romfs.bin`, `title.json` |
| Analyzer output | `~/Developer/<game>-local/generated/` |
| Python environment | `~/.venvs/oot3d`, made by `scripts/setup.sh GAME` |
| Symbian SDK and CLI | `~/symbian-sdk`, `~/.venvs/symbian` (symbian-platform 0.3.3) |
| Emulator | `~/Developer/Repo/EKA2L1`, built in `build/host` |

The display library of the SDK is rebuilt from the local `symbian-platform` tree
with `CaptureKey`, `ReleaseCapturedKeys` and `kEndKeyClose`, and
`cmake/guest_volume_keys.*` has `OpenVolumeKeyEventsL`. The originals are in
`~/symbian-sdk-backup-0.3.3-display`.

`scripts/env.sh` has all paths, `games/<game>/env.sh` what differs. Each can be
overridden from the environment. The first argument of every script is the game.

## Building and testing

```sh
common/tools/analyze_codebin.py --game games/GAME/local_assets/game \
  --output games/GAME/local_assets/generated
(cd games/GAME/runtime && symbian app build --project .)  # first time
scripts/emu.sh GAME build                                 # after that
pytest common/tests                                       # one run per directory
pytest games/oot3d/tests
pytest games/sm3dl/tests
common/tools/validate_shaders.py DIR                      # strict GLSL ES 1.00
scripts/selftest.sh                                       # platform, in EKA2L1
```

- `symbian app build` compiles twice to prove the result reproducible. `emu.sh
  build` compiles only what changed.
- New sources in `common/src/` join every game by themselves. A game's own sources
  are listed in its `CMakeLists.txt`.
- Hot files are built as ARM code (`-marm`), the rest as Thumb.
  `main_symbian.cpp` and `gles2_backend.cpp` must stay Thumb for the SDK's graphics
  ABI. Floating point is `SYMBIAN_TARGET_FPU=vfpv2`; never pass `-mfpu` yourself.
- The mixer test also builds for ARMv6 and compares hashes under Unicorn.
  `common/tests/dsp_arm_run.py` counts its instructions.

## Emulator

```sh
games/GAME/stage_drive.sh           # once: game data to the emulator's drive E
scripts/emu.sh GAME host            # start, muted
scripts/emu.sh GAME smoke NAME      # install, start, screenshot, error check
scripts/emu.sh                      # the other commands
```

- `host` sets the emulator's volume to 0. Run one emulator at a time.
- `install` replaces only the executable, so a game needs its SIS installed once:
  `symbian package`, then `POST /v1/apps`.
- The desktop shows whether pictures, counts and logs are right. **It says nothing
  about speed on the phone.** What compares is the number of instructions.
- With the Mac locked or its display asleep, each swap takes 20 ms more.
- The log stops growing at some 10 MB. Stop the emulator and empty it if `emu.sh
  log` prints nothing.
- Keys: `5` or Enter A, `1` B, `2` X, `3` Y, `4` L, `6` R, `0` or right soft key
  Start, `*` and `#` Select, arrows the stick, left soft key or call key the layout.

## Relocation regression

After a change to the analyzer or the loader, run with `dummy_pad_mb` 0, 4 and 12,
a new emulator each time, on the Dyncom CPU and with `OOT3D_TRAP_ENABLE=1`. EKA2L1
needs [patches 0001 and 0007](../eka2l1-patch/README.md), and its log filter
`System:info` and `Emulated.Stdout:trace`.

`common/tools/check_reloc_logs.py LOG0 LOG4 LOG12` checks the three logs, and
`merge_reloc_hits.py` lists the hits. A hit names the instruction and the old
address. The word that held it has to be found from there. Patch 0008 records
indirect jumps, to see which have run at all.

## Settings

`config.ini` is read from `E:\<game>\`, then `E:\Private\<UID>\`, then the same on
drive C; later files win. One `key=value` per line, all 0 by default.

| Key | Effect |
| --- | --- |
| `show_fps` | 1 frame rate, 2 one more line. In the menu |
| `perf_log` | 1 writes `perf.csv` and `stalls.bin`, 2 also times each draw, which costs speed. In the menu |
| `cpu_profile` | Samples all threads every 1 ms from second N on. In the menu |
| `cull_px` | Also drops draws smaller than N pixels. Distant objects vanish |
| `motion_scale` | Sensitivity of tilt aiming in percent, 0 is 100 |
| `dummy_pad_mb` | Moves the image by N MB |
| `trace_svc` | Prints the first N system calls |
| `dump_shaders` | Writes the GLSL to `shaders\` |
| `dump_audio` | Writes N seconds of sound to `audio.raw`; changes the timing |
| `collect_programs` | SM3DL, desktop: generates shaders for the 808's limits and writes them to `programs.bin` |

## Measuring

`perf.csv` has a line per second. The columns are named in `gpu/perf_format.h`.

- `frames` counts pictures shown. `cmd_us` is the time of command lists including
  waits, `cmd_cpu_us` the CPU time of the GPU thread in them, `wait_us` its time
  without work.
- `compile_us` contains `link_us`, `link_status_us` and `reflect_us`, but not
  `first_draw_us`. `prewarmed` and `warm_used` count the programs from the list.
- `prog_us` to `draw_us` are valid only where `draw_timing` is 1.
- `unfocused` and `focus_lost_n` mark seconds to leave out.

```sh
common/tools/stall_trace.py stalls.bin --min-ms 8
common/tools/cpu_profile.py profile.bin --elf GAME.elf --from 40 --to 60
common/tools/resolve_crash.py fatal.txt --elf GAME.elf
```

The ELF must be from the same build. Samples in kernel call stubs are waits, not
work. On the desktop the sampler needs EKA2L1 patch 0006 and
`EKA2L1_THREAD_CONTEXT=1`. It has crashed OoT3D 0.4.84 on the phone after a few
seconds; the reason is unknown.

## Phone packages

1. Raise the version in `games/GAME/runtime/symbian.toml`.
2. Run `scripts/phone_build.sh GAME NEW_DIR` with a directory below
   `~/Developer/<game>-local/`. It leaves the unsigned `.sisx`, the executable and
   its ELF. Keep all of them: logs from the phone need that ELF.
3. Put the `.sisx` where the user can fetch it. A changed relocation table, patch
   file or shader list has to go along.
