# Architecture

The runtime loads the game's `code.bin`, moves it, patches it and jumps in. Every
system call lands in a high-level replacement of the 3DS system. What differs per
game is in [OoT3D](../games/oot3d/README.md) and
[SM3DL](../games/sm3dl/README.md).

## Relocation

A 3DS image is linked to `0x00100000`. On Symbian the data of the host program
starts at `0x00400000`, so the image has to move. Image and trampolines go into
one `CreateLocalCode` chunk, which is readable, writable and executable. A missed
pointer crashes below `0x00400000`; above, it silently reads or writes the host's
data.

`common/tools/analyze_codebin.py` works on the Mac and writes `<game>.reloc`,
`<game>.patch`, a report and `pointers.tsv` with the reason for each decision.

- Recursive descent finds the code. A word is a pointer if it comes from a literal
  pool, `.rodata` or `.data` and leads to a known entry, a jump table or anything
  outside `.text`. PC-relative offsets, IPC headers and runs of small halfwords
  are filtered out. Containers without CPU pointers (DSP firmware, shaders) and
  strings between functions are skipped.
- `games/<game>/tools/reviewed_words.py` overrules the heuristics with words
  checked by hand. It holds only for the image whose SHA-256 it names, which is
  also how the analyzer tells the games apart.
- Two rules came after OoT3D's result had been audited, and `LATE_RULES = False`
  keeps them off there: unaligned words that address no string are data, and a
  bare `svc; bx lr` is patched at the SVC. Without them, new analyzer versions
  keep producing the files that phones have, byte for byte.
- capstone 5.0.7 takes `bx lr` for not reading LR and `svc` for writing it; the
  decoder corrects both.

A trap on the old addresses (see [regression](development.md#relocation-regression))
finds a missed pointer when its path runs. It cannot find data that was changed by
mistake.

### Patches

All replace one word by one word (format 6).

| Type | Replaces |
| --- | --- |
| `SVC_WRAPPER_B`, `SVC_INLINE_BL` | System calls. Inline sites use BL only where LR is proven dead |
| `TLS_TAIL_B`, `TLS_INLINE_BL`, `TLS_SITE_B` | `MRC` reads of TPIDRURO. Sites with LR alive get a stub each |
| `REGION_BASE_SITE` | Immediate bases of heap, MAP, AUX (stacks) and VRAM |
| `REGION_IMM_SITE` | Range checks against VRAM, linear memory and AUX |

- A missed `MRC` raises no error: the emulator reads 0, the phone a value of
  Symbian. Count them all.
- A missed range check shows as a hang. GX DMA skips a target it does not take for
  VRAM, and the interrupt never comes.
- The game turns virtual into physical addresses with the 3DS's fixed offsets, but
  holds host addresses. The GPU therefore gets linear memory at host
  `+0x0C000000` and VRAM at host `-0x07000000`; `transfer.cpp` undoes it.

`games/<game>/runtime/src/game_patches.cpp` can edit the game's own logic. It
checks the original words first.

## Threads and locks

- Every guest thread gets a stack slot aligned to 256 KB, and the TLS stubs find
  the slot by clearing the low bits of SP. Whatever calls into the guest must run
  on a slot. A thread that ends still stands on its slot, so `ReapThreads` frees it
  at the next thread creation.
- One lock protects the HLE kernel. **Each thread waits on its own semaphore**, and
  whoever signals wakes only threads whose condition holds. Broadcasting through a
  condition variable once powered the 808 off now and then. The cause is not
  proven; do not go back to it.
- `WaitSynchronizationN` drops the lock while it waits and must hold references to
  its objects.
- The kernel has to exist before `gpu::Start`.
- The GPU thread and the guest's main thread have the same priority; both higher
  and lower were slower. `dsp-frame` is above them. Whether guest threads below
  the main thread also run lower here is up to the game (`kBackgroundThreads` in
  `game.h`): SM3DL's loaders would starve.
- Host threads set FPSCR to flush-to-zero and default NaN with `ctr_set_runfast`,
  as the guest does. With Symbian's default, denormals trap into the kernel.
- `WatchFaults()` comes first in each thread. A CPU fault then leaves a report in
  `fatal.txt`; page faults, unaligned access and VFP support code never get there.
- `CheckHostThreads()` stops the game if a host thread has ended.

The process runs at `EPriorityHigh` (450) in front and 250 in the background. While
a Y2R (video) session is open it drops to 350: at 450 a player thread that polls
froze the whole phone.

## Memory

- Heap and linear memory of the guest are one chunk each, 128 MB of address space.
- The host heap may grow to 128 MB. The SDK has no option for it, so
  `phone_heap.py` edits the executable.
- **The C++ allocator has only about 32 MB** and used to end the calling thread
  without a word (`User::Exit(-4)`) when that was used up. `new_fallback.cpp` now
  sends blocks above 64 KB, and everything once it is full, to the process heap.
  `native_heap.h` does so explicitly for blocks known to be large.
- `sscanf` ends the thread as well, and `printf` has no floating point. Parse and
  format by hand.

## Graphics

- GSP commands run in order on the GPU thread, which also raises their interrupts.
  A present request keeps its place in that queue.
- VBlank comes at 60 Hz. When a picture for the second VBlank is almost done (its
  main command list was submitted), that VBlank waits up to 3 ms. Later ones keep
  their beat. No picture is skipped: a late one slows the game.
- `Swap` waits until the GPU thread is idle for 2 ms or the next present comes.
- Written guest memory is tracked by 4 KB pages. Textures, vertices and indices are
  also checked again every few frames, because games write without a flush.
- PICA details: topology 3 is a triangle list as well; "previous" is zero in the
  first combiner stage; **MUL gives zero if either operand is zero**, or sprites
  turn into NaN.
- Geometry shaders with a fixed input run on the CPU. Variable and subdivision
  input stop the game: no sample is known.
- **Culling.** The part of a vertex shader that makes the position is cut out when
  the program is made. If it is affine in one input, the bounding box of each draw
  tells whether it is out of view. `cull_px` also drops small draws, visibly.
- Mode 7 fog (gas) is an approximation in one pass.
- `eglQueryProfilingDataNOK` (graphics memory in use) is only for error reports: it
  stops the 808 for about 35 ms.

### Files

| Files in `runtime/src/gpu/` of a game | Task |
| --- | --- |
| `pica_cmd`, `pica_regs` | Command lists to register state |
| `renderer`, `renderer_internal.h` | A draw call from start to end |
| `render_target` | Color and depth buffers, what the screens show |
| `program_cache`, `program_warmup` | Registers to a linked program; the lists of programs to link ahead |
| `stages` | SM3DL: which stage the game loads |
| `uniforms`, `constant_upload.h` | Constants, light tables, fog |
| `fixed_function`, `vertex_streams` | GL state; buffers, bounds, attributes |
| `vshader_trans`, `tev_shader_gen`, `lighting` | PICA to GLSL |
| `texture` | Decoding and cache |
| `gles2_backend` | Window, GPU thread, input events, error reports |

These are kept per game because their optimizations differ and each has been
verified only with its game. The rest is in `common/src/gpu/`.

### `GL_OUT_OF_MEMORY` on the 808

Programs can compile and link and then fail in their first draw with error 1285.
Afterwards GL is unusable, and going on can hang the phone. This is the shader
compiler running out of registers, not memory. Stay within the
[limits](performance.md#limits-of-the-gpu); the emulator has none of them, so a new
form of shader needs the phone.

- Do not read a dynamic row once and keep it for several uses. It links, and then
  fails in the draw.
- Decide branches that are constant for a draw while translating.
- On an error the runtime destroys the context before it exits, so that the phone
  survives. The error is found later than it is made: the report's "last clean
  check at draw" bounds it.

## Audio

- `dsp_core` does the work of the DSP firmware on the shared memory areas. Output
  goes to `CMMFDevSound`, started with the first block that is not silent.
- Speed is adjusted by up to 0.5% to hold the buffer level. A thread of its own
  sends the DSP interrupt: polling for the kernel lock in the mixer starved it.
- Mixing at half the rate is the default and not audible on the 808. Reverb, delay,
  clipping and interpolation are close to the original, not equal to it.
- The SDK sets full volume whenever playback starts, so the volume is set again
  after each start and underrun.

## Input

- The touch stick has no dead zone and full deflection at 48 of 640×360 units.
- The 808 has no gyroscope. While L is held, roll and pitch from the accelerometer
  are turned into angular velocity in the HID shared memory. The sensor runs only
  if the game enables the gyroscope.
- The End key belongs to the phone application. In front, the game captures it and
  the camera key at the highest priority, which needs `SwEvent` and an unsigned
  package, and gives them back when it loses focus.
- Volume keys arrive only as RemCon commands on the audio thread, and block touch
  while held, so they cannot be game buttons.
- The software keyboard is not drawn. It answers at once.

## Files and saves

- RomFS is served from `romfs.bin` with 64 KB of read-ahead.
- Saves live only in `E:\Private\<UID>\save\` and are formatted by the game.

## Phone package

- The SIS must name the targets `0x20022E6D`, `0x2003A678` and `0x2003AB64`. The SDK
  leaves them out; `phone_sis.py` adds and checks them.
- The SDK's E32 writer takes at most 16 DLLs. That is why the menu does without
  `gdi.dll`.

## Differences of EKA2L1

- Only the Dyncom CPU has exact trap addresses. Dynarmic is the one for daily use.
- Its GL has no shader limits, a 24-bit depth buffer with stencil (the 808 has 16
  bits and no stencil), and does not know the locations of `c[n]`, so constants are
  uploaded in one piece.
- `glViewport` is not kept per framebuffer. Try viewport changes on the phone.
- CPU faults end the thread without the program's handler.
- `RSemaphore::Wait` does not return `KErrTimedOut`.
- A second start of a game in the same emulator process crashes the emulator.
