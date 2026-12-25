# EKA2L1 patches

Diagnostics and fixes for the working tree in `~/Developer/Repo/EKA2L1`.

## Rules

- One file per topic, `NNNN-topic.patch`, exported with `git diff -- FILES` and
  listed below. Leave out the user's own changes in that tree.
- Never commit them to a branch of EKA2L1 or send them upstream.
- Diagnostics are switched on by environment variables. Off, they change neither
  behavior nor log. 0004 and 0005 are fixes and always active.
- After an update of EKA2L1: `git apply --3way`, `ninja -C build/host eka2l1_qt`,
  then `scripts/emu.sh GAME smoke NAME`.

| File | Made for | Purpose |
| --- | --- | --- |
| `0001-3ds-reloc-trap.patch` | `e23eb7180` | Trap on old addresses |
| `0003-gdbstub-null-thread.patch` | `e23eb7180` | The GDB stub survives without a thread; with the trap it listens only locally and leaves low addresses alone |
| `0004-kernel-condvar-mutex-handover.patch` | `e23eb7180` | Two kernel errors in condition variables and mutexes |
| `0005-gles-mirrored-repeat.patch` | `e23eb7180` | Accepts `GL_MIRRORED_REPEAT` |
| `0006-thread-context.patch` | `1fc998a29` | `RThread::Context` for the CPU profile |
| `0007-desktop-trap-backend.patch` | `4f9f13168` | Logs the CPU backend in use. Needs 0001 |
| `0008-dyncom-edges.patch` | `4f9f13168` | Records indirect jumps. Needs 0001 |

## 0001: relocation trap

`OOT3D_TRAP_ENABLE=1` makes the emulator read this line from the guest's
`RDebug::Printf` and clear the CPU's TLB:

```text
OOT3D_TRAP base=0x%08x end=0x%08x img_end=0x%08x delta=0x%08x
OOT3D_TRAP off
```

`base` to `end` is the chunk with the 3DS code, `img_end` the end of the original
image, and `delta` must be `base - 0x00100000`; otherwise the line is dropped with
`malformed marker`. The window holds for all processes, so the runtime sends `off`
before it exits.

The trap covers `0x00100000` to `img_end` without the chunk. Pages in it never enter
the TLB.

- Unmapped addresses are always reported and then fault as usual. Mapped ones, which
  begin at `0x00400000`, are reported only if the PC is in the chunk.
- Jumps into the range are always reported, with `is_write=2`.
- `MRC p15,0,Rd,c13,c0,3` in the chunk is reported as `MISSED_TLS`.

```text
MISSED_RELOC guest_pc=0x%08X orig_pc=0x%08X lr=0x%08X addr=0x%08X is_write=%d
MISSED_TLS guest_pc=0x%08X orig_pc=0x%08X lr=0x%08X
```

Each pair of PC and address is logged once, up to 4,096. `orig_pc` is `0xFFFFFFFF`
outside the chunk. **Use Dyncom**: Dynarmic's PC is not exact and it has no
`MISSED_TLS`.

`OOT3D_TRAP_BREAK=1` hands the thread to a connected GDB instead (`enable-gdb-stub`),
with the registers from before the access. Without GDB the thread reads 0 and goes on.

## 0004: condition variables and mutexes

The runtime's lock lost its exclusion with several threads, seen as `Calling signal
with the caller not being the holder`.

- `condvar::unblock_thread` made the thread ready before it waited for the mutex, so it
  ran without the lock. It now stays blocked.
- `mutex::signal` did not set `lock_count` to 1 for the new holder.

## 0006: thread context

`EKA2L1_THREAD_CONTEXT=1` returns R0–R15 and CPSR of a thread. Use it to check the
profiling tools, not to see where time goes.

## 0008: indirect jumps

`OOT3D_TRACE_EDGES=1` together with the trap, on Dyncom, with `Memory:info` in the log
filter. Writes `OOT3D_EDGE src=0x… dst=0x…` in original addresses for register `BX`
(not LR) and `BLX`, and for `ADD`, `MOV`, `CPY` and `LDR` to PC. Targets outside the
chunk are `0xFFFFFFFF`. Sources beyond the image are the runtime's trampolines. It stops
at 32,768 pairs with `OOT3D_EDGE limit reached`. Not for timing.

To check the recording with OoT3D: `0x001B2230` has 781 targets during startup.
