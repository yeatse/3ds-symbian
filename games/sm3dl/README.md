# Super Mario 3D Land

`CTR-N-JREC`, the Chinese text version.

| | |
| --- | --- |
| Program ID, UID | `0004000000089F00`, `0xE56E3D1A` |
| CCI SHA-256 | `dde3c8bddbcb908aeada9cc793c3deac79c3132a4dc37b5d58afaf0f6243a629` |
| `code.bin` SHA-256 | `11ca2f6fa7e8b9553737830899787e7236f4fdbf8b96ed03c99fbe6a8939b37d` |
| Emulator | `~/Developer/sm3dl-local/desktop`, port 18768 |
| Phone logs and releases | `~/Developer/sm3dl-local/phone/v0.1.N/` |

The CIA next to the CCI is encrypted and of no use. The game also needs the system's
Mii data, or it stops: `tools/make_mii_romfs.py` makes `mii.romfs` from Azahar's free
replacement. A dump from your own console works too.

## State

Courses start and can be played on the 808 from 0.1.2 on, with picture and sound in
order. On the desktop, 12 courses from all eight worlds have been entered.

- Not checked: finishing a course, continuing a save, and 0.1.11 on the phone.
- When the opening movie changes to the map, one frame is plain blue. The game
  draws nothing there.
- The analyzer leaves a few immediates for linear memory and AUX unrecognized.
  None has caused trouble.

## What is special

- **One step of the game is 1/30 s.** The frame function `0x1CF14C` computes and draws
  once per picture (`0x1CFA2C`); `0x1CF484` waits for two VBlanks. The game swaps twice
  per picture, so swaps are not frames: adding steps made it run at double speed. A
  late picture slows the game down.
- **Three patches** in `game_patches.cpp`: no right eye (`0x1CFAD8`); no lower screen
  while it is hidden (`0x1CFB0C`); and where a course ends the still it shows during a
  change of scene (`0x163828`, `0x256914`), it also drops a request for one that the
  hidden screen never took. Otherwise the still covers that screen once it is shown.
- Both screens share one 240×400 render target. The image behind it changes with every
  display transfer.
- Vertex shaders have more than 8 inputs. Those with a fixed value become uniforms.
- Shadows are stencil volumes. The 808 has no stencil, so it draws none. Logic
  operation NOOP must turn color writes off, or black pillars appear.
- Loader threads rank below the main thread and would starve on Symbian, so
  `kBackgroundThreads` is false. A course has 17 threads and makes new ones each time.
- The game flushes 43 MB in one call every frame. Flushes from 1 MB on are ignored;
  textures and tables are sampled at each use and compared in full every 8 to 32
  pictures. A partial change can show up to half a second late.

## Shaders

The game's one large vertex shader exceeds the
[limits of the 808](../../docs/performance.md#limits-of-the-gpu) in many variants. All
of these are rewritten to fit; none falls back to the CPU. Before a release, scan
them (about 20 s):

```sh
tools/scan_shaders.py --out ~/Developer/sm3dl-local/generated/scan \
  local_assets/game/code.bin local_assets/game/romfs
```

It generates the variants of all 20 vertex shader entries, up to 6,000 each where
there are too many to finish, and runs `gpu_limits.py` on them. Fragment shaders come
from materials: collect them with `dump_shaders=1` and check them the same way.

- Skinning with three and four bones moves positions by all bones, but normals only
  by the heaviest.
- Four bones with both normal and tangent has no proof on the phone. It has not
  appeared in the 12 courses.

**Shader list.** `programs.bin` holds the programs of all worlds and which stage
draws them. Graphics memory has room for about half of them, so they are linked when
needed, each drawn once with the vertex layout and state of its first real draw:

- at the start, with progress shown, those of the title and its demo, and those that
  at least 10 stages draw;
- while the game loads a stage, those of that stage, one between two batches of GPU
  commands. A stage is known by the place of its `StageMap1.szs` in `romfs.bin`.

At most 440 programs stay linked; the one not used for longest goes. What is drawn
is remembered on the phone, with its stage. `events.log` has the number of entries
read, or the error, the graphics memory in use after the start, and for each stage
the programs to link and the time that took.

Collect the list on the desktop with `collect_programs=1`, one file per world and one
for the title with its demo, and combine them:

```sh
tools/merge_programs.py ~/Developer/sm3dl-local/generated/programs.bin IN...
```

The list also maps the hash of a draw's PICA state to its program, so that a known
program needs no GLSL generated. These keys hold for one state of the generator's
sources; the build compares a hash of them. Without matching keys, entries match by
the full text of a shader. **After any change to the files listed at the end of
`runtime/CMakeLists.txt`, collect again**, or the list only costs time.

## Optimizations of its own

| File | Does |
| --- | --- |
| `vertex_specializer.h` | Folds what is constant during a draw: branches, bone indices, unused outputs |
| `derived_rows.h` | Multiplies chains of matrices once per draw on the CPU |
| `index_clusters.h` | Culls within a mesh, 64 triangles at a time |
| `lighting.h` | One light without shadow is computed per vertex, its tables as four line segments |
| `tev_shader_gen` | Each combiner result becomes a sum of varyings times textures. Clamps that are not linear stay per pixel: they shape the edges of grass |
| `renderer` (`HeldDraws`) | Draws sky and transparent objects last. One that a farther opaque object should cover now shows on top |

Highlights and fog per vertex differ slightly from the original. Constants go up in
pieces of at most 32 rows, which needs the location of `c[n]`; `const_rows /
const_calls` above 32 in `perf.csv` means the driver does not give it.

## Performance

Course 1-1 on the 808 in 0.1.2: 26.4 pictures per second with 96 draws, 27.3 without
seconds that compile. A picture takes 17.9 ms of the GPU thread and 8.3 ms of the main
thread, and is 3.3 ms too long. The start of 7-4 has 150 draws and reaches 25. The
title's demo keeps 29 to 30 in 0.1.4 while no program is new, at 17 to 21 ms of both
threads.

On the desktop, per picture, 5 seconds at the start of a course:

| | Instructions | GPU thread | Draws | Vertices | Vertex statements × vertices |
| --- | ---: | ---: | ---: | ---: | ---: |
| Water Temple, OoT3D | 5.21M | 2.55M | 116 | 19.0K | 716K |
| 1-1 | 4.60M | 3.26M | 110 | 13.3K | 1,065K |
| 2-1 | 4.99M | 3.67M | 149 | 38.6K | 3,265K |
| 4-1 | 5.20M | 3.69M | 186 | 29.3K | 2,514K |
| 7-1 | 5.86M | 4.37M | 186 | 21.8K | 1,562K |
| 7-4 | 6.62M | 4.67M | 178 | 39.4K | 3,371K |
| 8-5 | 4.43M | 3.11M | 139 | 30.2K | 2,582K |

These are from 0.1.1. The heaviest is 7-4. Vertex work is what this game has more of
than OoT3D. Running, crowds of enemies and bosses are not in the table.
