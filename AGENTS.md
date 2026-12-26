# AGENTS.md

Start with [README.md](README.md). Each game's README has the facts that hold
for that game only: never carry an address, a count or an offset over.

Docs are not a diary. Write only the key conclusions that hold now, and replace
what is outdated instead of adding to it. How a result was reached, the reasons
for a change and its measurements belong in the commit message; git keeps the
history. Look at "Tried and dropped" in
[docs/performance.md](docs/performance.md) before any performance work.

## Hard rules

- **Game data stays out.** The game files and everything derived from them live
  only in `~/Developer/<game>-local/` on the user's Mac, mode 700, and for OoT3D
  also in `/root/oot3d-local/` on the server. `games/<game>/local_assets` is a
  git-ignored link to it. Never commit game data, copy it to another machine or
  send it to an outside service, and never paste longer stretches of disassembly
  or resources into logs or docs. The one exception is the user's own copy of
  the SM3DL files in `~/Downloads`. Addresses, sizes, counts and hashes are fine.
  A shader list (`programs.bin`) is game data.
- Unpacking takes decrypted images only. No console keys, no decryption.
- Never push game data or change the repository's visibility.
- Patches of guest code replace words in place, same length. TLS comes from
  256 KB aligned stack slots, never from the kernel keeping TPIDRURW. Call
  `User::IMB_Range` after writing code and before entering the guest.
- Shaders are strict GLSL ES 1.00 within the
  [measured limits of the 808](docs/performance.md#limits-of-the-gpu).
- No silent errors: an unknown SVC, IPC command or format prints everything
  about the call and stops.
- `common/src/patch_format.h` and `common/tools/patch_format.py` are one binary
  contract. Change both and raise the version.
- EKA2L1: change only the working tree in `~/Developer/Repo/EKA2L1`, never
  commit there or send anything upstream. The user has uncommitted work of their
  own in it. Diagnostics are off unless an environment variable turns them on;
  export patches to `eka2l1-patch/`. `OOT3D_TRAP*` and `OOT3D_EDGE*` are the
  names of that protocol, for every game.
- The saves in the emulators are the user's progress. Back them up before a run,
  compare or restore them after. Each game has its own emulator directory and
  port (`games/<game>/env.sh`). Run one emulator at a time, muted.

## Ask first

- Changing the patch format or a rule above.
- Anything that needs the phone, or something only the user has.
- Changing what EKA2L1 does beyond diagnostic switches.
- Deleting anything in a `*-local` directory, or less than 3 GB of free disk.

Decide everything else yourself if code, docs or a measurement can answer it.
Commits may be pushed to `origin` directly.

## Code

- C++20 in the style of `runtime/.clang-format`. Errors are return values or
  Symbian error codes, not exceptions. Assembly is GNU syntax, `.arch armv6k`.
- Python tools are executable scripts with Google style docstrings and pytest
  tests.
- Comments are in English and say only what the code cannot.
- What works for every game goes into `common/`. A change there needs the tests
  and an emulator run of every game.
- Once an experiment is decided, delete the losing branch and its switch.
