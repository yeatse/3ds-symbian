# Performance

The goal is 30 pictures per second in heavy scenes, 33.3 ms each. A picture that
misses the second 60 Hz refresh waits for the third, so saved milliseconds show
only once they cross that line. Numbers per game are in
[OoT3D](../games/oot3d/README.md#performance) and
[SM3DL](../games/sm3dl/README.md#performance).

## Limits of the phone

The Nokia 808 has one ARM11 core at 1.3 GHz with VFPv2, a 32-byte cache line and
no hardware prefetch. Guest, GPU thread, mixer and driver share that core. Work
in the guest and the GPU thread adds up, although the code overlaps them.

| | Cost |
| --- | --- |
| A draw, on the GPU side | about 85 µs, and 1.5 µs more per MAD in the vertex shader |
| `glUniform4fv` of a few rows | 3–6 µs |
| `glUniform4fv` of 64 rows and more | 60–210 µs of CPU, sometimes waits of 15–110 ms |
| A new program | about 71 ms: 40 to compile, link and ask for locations, the rest in its first draw |
| The same program with another vertex layout | about 31 ms in the first such draw: strides and offsets are compiled in |
| Graphics memory of a linked program | 110–150 KB, given back when it is deleted |
| Bounding box of a draw | about 0.2 µs per vertex, one cache miss each |
| `eglQueryProfilingDataNOK` | about 35 ms |
| `glGetError` after a first draw | 32 ms typical, up to 91 ms |

### Limits of the GPU

BCM2763, VideoCore IV, OpenGL ES 2.0, with 128 MB of graphics memory, of which the
system has about 26 MB. When it runs out, the whole phone crawls and the game dies.
The emulator has no such limit. The driver reports:

| `GL_MAX_…` | |
| --- | ---: |
| `VERTEX_UNIFORM_VECTORS`, `FRAGMENT_UNIFORM_VECTORS` | 128 |
| `VARYING_VECTORS`, `VERTEX_ATTRIBS` | 8 |
| `TEXTURE_IMAGE_UNITS` | 8 |
| `VERTEX_TEXTURE_IMAGE_UNITS` | 0 |
| `TEXTURE_SIZE`, `RENDERBUFFER_SIZE` | 2048 |

- Present: ETC1, paletted textures, NPOT, `depth24`, half-float vertices, EGL
  image, BGRA8888.
- Absent: vertex array objects, packed depth and stencil, `mapbuffer`, program
  binaries. So there is no stencil, and every start compiles from source.

What the compiler accepts, measured with probes and with programs of the games:

| Vertex shader | Limit | Beyond it |
| --- | --- | --- |
| Dynamic uniform reads, `vec4` | 15 | Linking fails, `CUSTOM-8` |
| The same, `vec3` / `vec2` | 21 / 31 | The same |
| Dynamic reads if any is outside `dot()` | 13 | First draw fails with 1285 |
| Dynamic rows kept in a variable for several uses | 3; 6 fail, 4 and 5 untested | The same |
| Scalars alive at once | 47 (fragment shader: 40) | The same |

Reads count in the source, also of the same address twice. Static indices are
free. The limits are for this phone's driver and the shaders tried, not for the
chip. `common/tools/gpu_limits.py` checks GLSL files against them: it finds 25 of
26 programs that failed on the phone and wrongly rejects 8 of 29 that work.

## What helped

| Area | What is done |
| --- | --- |
| Pace | A VBlank waits up to 3 ms for a picture that is almost done |
| Present | `Swap` when the GPU thread is idle, so commands do not queue behind it. Costs about a frame of delay |
| Pixels | Native 240×400, no supersampling. The hidden screen is not drawn |
| Commands | Table dispatch for register writes, prefetching, floats decoded in one pass |
| Constants | Only rows that changed; bones only as far as the mesh uses them |
| Vertices | Static data in GL buffers. Draws out of view are skipped |
| Checks | Page tracking of guest writes; what looks unchanged is compared again only every few frames |
| GL state | Set only when it changes |
| Textures | ETC1 is passed on in its native form, others decode to 16 bits |
| Threads | A thread is woken only if its condition holds |
| Sound | ARMv6 DSP instructions, half rate |
| Compiling | Finished shader objects are reused, programs are made at startup or while a stage loads, and a known one needs no GLSL generated |
| Build | `-O2`, ARM code for hot files, RunFast floating point |

## Tried and dropped

| Idea | Result |
| --- | --- |
| Skipping pictures when late | One picture in three refreshes, then a skipped one in one: 30 FPS in the game, 15 on the screen |
| GPU thread above or below the main thread | Both slower: 27.1 → 20.8 FPS, and 1 FPS less |
| Position and normal bones in one array | 18 dynamic reads, does not link |
| Smaller viewport, to test for fill rate | No change in OoT3D: pixels were not the limit |
| Early flush, blending replaced by overwriting | No change |
| Merging draws | Only 12% of neighbors fit, about 1 ms |
| Merging short vertex streams | No steady gain |
| Comparing constants by value before the upload | 11% fewer rows, used up by the comparing |
| `glUniform4f` for single rows | No difference |
| Replacing engine functions, caching translated draws | At most 1 ms: building commands is cheap for the guest |
| Multiplying matrices on the CPU for every draw, in OoT3D | Its matrices are identity or sparse; dropping zero terms is enough. SM3DL does gain |
| Hardware audio decoding, converting ADPCM ahead | Little gain for much work |
| `-O3` | 98.6% of the runtime's time is in ARM code already |
| VFP short vectors, tighter bounds data | Below 0.3 ms: memory is the limit |
| Backface culling by cluster | 6% fewer indices at best, more in one course |
| Reordering triangles by position | A fifth more vertices shaded |
| Waking on an event instead of polling for the late VBlank | 0.5 ms, and relies on a habit of the game |
| Regular checks of graphics memory | Each stops the 808 for 35 ms |
| Compiling in a second thread with a shared context | It works, but draws wait for it: 24 ms instead of 4 for a small one, up to 64. No better than compiling in place |
| Looking further into the GL driver | The user decided against it |

## Lessons

- **Only the 808 tells what is fast.** The desktop compares instruction counts and
  finds errors.
- When pictures are late, look for the sum of the work first. A single culprit is
  rare; the pace of the VBlank was never one.
- Long stops without CPU time are waits in the driver: a new program, a large
  constant upload, a query. More work on the CPU side does not shorten them.
- Wall-clock times of short sections are 1.4 to 2.5 times too long, because
  other threads run in between. Compare CPU time.
- Timing every draw costs 1 to 1.3 ms per picture, and logs can stall as well.
- Count presented pictures, not swaps or game frames.
- Fewer instructions help little where the time goes into cache misses.
- Compile stutter ends with the shader list, not with faster generation: writing
  the GLSL is 14% of the cost of a program. The list only helps if its draw at
  startup has the vertex layout of the real one; no other state is known to matter.

## Experiments

- Compare within one package and one kind of timing, on the same route. Leave out
  seconds with compiling, texture uploads or lost focus.
- Match windows by draws and vertices per picture.
- A switch lives as long as its experiment. Keep the winner, delete the rest, and
  put the numbers into the commit message.

Older measurements are in the history: `git show 8d9f833:docs/performance.md` and
`git show 0d9fbc6:docs/decisions.md`, both in Chinese.
