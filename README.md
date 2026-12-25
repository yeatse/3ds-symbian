# 3ds-symbian

Nintendo 3DS games running natively on the Nokia 808 PureView (Symbian Belle
FP2). A 3DS game is ARMv6K code, and so is the phone's processor: the game's own
code is relocated, patched in place and run directly. A runtime stands in for
the 3DS system and draws its PICA200 graphics with OpenGL ES 2.0.

| Game | Title | State |
| --- | --- | --- |
| [`oot3d`](games/oot3d/README.md) | The Legend of Zelda: Ocarina of Time 3D, `CTR-P-AQEW` | Playable, 27–30 FPS on the phone |
| [`sm3dl`](games/sm3dl/README.md) | Super Mario 3D Land, `CTR-N-JREC` | Courses playable, 25–30 pictures per second on the phone |

**No game data is included, and none may be added.** Bring your own legally
obtained, decrypted image of exactly these versions.

## Quick start

On an arm64 Mac with the Symbian SDK, see [development](docs/development.md):

```sh
scripts/setup.sh sm3dl
common/tools/extract_cia.py GAME.cci games/sm3dl/local_assets/game
common/tools/analyze_codebin.py --game games/sm3dl/local_assets/game \
  --output games/sm3dl/local_assets/generated
scripts/phone_build.sh sm3dl
```

## Documentation

- [User guide](docs/user-guide.md): installing, controls, menu, logs
- [Architecture](docs/architecture.md): how the code runs, and why it is so
- [Development](docs/development.md): setup, building, testing, profiling, packages
- [Performance](docs/performance.md): limits of the phone, what helped, what did not

## Layout

| Path | Contents |
| --- | --- |
| `common/src/` | Runtime every game shares: loader, HLE, audio, input, menu |
| `common/tools/`, `common/tests/` | Static analyzer, unpacking, profiling, packaging, and their tests |
| `games/<game>/runtime/` | SDK project of a game, its graphics code and settings (`game.h`, `symbian.toml`) |
| `games/<game>/tools/`, `tests/` | What only this game needs |
| `scripts/` | Setup, emulator control, phone packages; the first argument is the game |
| `eka2l1-patch/` | Diagnostic patches for the EKA2L1 emulator |
| `selftest/` | Checks what the runtime needs from the platform |
