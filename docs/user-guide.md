# User guide

For the Nokia 808 PureView (RM-807, Belle FP2). The packages also name
Symbian^3 and Belle phones as targets, but only the 808 has been tried.

## Installing

The phone must accept unsigned packages with system capabilities: the runtime
declares `SwEvent` to take over the End and camera keys. Leave 500 MB free
on drive E.

1. Copy the game's folder (`oot3d` or `sm3dl`) to the root of drive E over USB.
2. Disconnect mass storage, open the `.sisx` in the phone's file manager and
   install it to drive E.
3. Start it from the menu.

An update needs only the new `.sisx` unless its notes say otherwise. Back up the
saves in `E:\Private\<UID>\save\` before uninstalling.

| Files in `E:\oot3d\` | Bytes |
| --- | ---: |
| `code.bin` | 4,624,384 |
| `romfs.bin` | 455,483,392 |
| `oot3d.reloc` | 410,444 |
| `oot3d.patch` | 3,260 |

`E:\sm3dl\` holds `code.bin`, `romfs.bin`, `sm3dl.reloc`, `sm3dl.patch`,
`mii.romfs`, `exefs_*.bin` and, optional, `programs.bin`. The last one lists the
game's shaders. With it the start takes some seconds longer, with a progress
display, as does the first visit to a course, and the game no longer stops when
something new comes into view.

Never pass on game files, files made from them, or saves.

## Controls

Held sideways. The stick is at the lower left and moves under a thumb that comes
down next to it: the further it is pushed, the faster you go. A, B, X and Y are at
the right, L and R in the upper corners.

| Input | Does |
| --- | --- |
| Triangle, lower right, or right soft key | Start |
| Eye, lower left | Hides or shows the buttons |
| Call key or left soft key | Top screen only, or both screens side by side; touch the lower one directly |
| Camera key, half or fully pressed | L, can be held |
| Volume keys | Volume of the game, 2 of 10 at the start |
| End key | Menu |
| Tilting while L is held | Aims where the game uses the gyroscope: turn like a wheel, lean the top back to look up |

The menu switches the frame rate display, the performance log and the CPU profile,
and quits the game (press twice). The game goes on while it is open.

## When something goes wrong

Quit through the menu before taking files, so that logs are complete.

| File in `E:\oot3d\` or `E:\sm3dl\` | Contents |
| --- | --- |
| `fatal.txt` | Why the game ended: an error the runtime found, or a CPU fault |
| `fail_gl.*`, `shaders\` | The shader the driver refused |
| `perf.csv`, `stalls.bin` | "Perf log" in the menu: a line per second, and single slow calls |
| `profile.bin` | "CPU profile" in the menu |
| `events.log` | Key, focus and close events |

For stutter, switch on the performance log when it happens, play on for a few
seconds after it is over, and quit. The first time in a run the log replaces the
old file. The settings can also be made permanent in
[`config.ini`](development.md#settings).
