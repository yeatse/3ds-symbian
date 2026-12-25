# Reverse engineering

All addresses are those of the original image of `CTR-P-AQEW`.

## Image

| Section | Address | Bytes | Offset in `code.bin` |
| --- | --- | ---: | --- |
| `.text` | `0x00100000` | 3,994,564 | `0x000000` |
| `.rodata` | `0x004D0000` | 203,520 | `0x3D0000` |
| `.data` | `0x00502000` | 419,992 | `0x402000` |
| `.bss` | after `.data` | 414,344 | |

The image ends at `0x005CE000`. `code.bin` has 4,624,384 bytes. The main thread's
stack has 16 KB. RomFS holds 1,771 files, 436 MB, among them 461 ZAR archives and 724
ZSI scenes; none contains ARM code.

## Analyzer result

| | |
| --- | --- |
| Code, data, undecoded in `.text` | 3,717,324, 265,316, 11,924 bytes. No Thumb |
| Functions, jump tables | 13,685, 444 |
| Relocations | 34,202: 34,188 image pointers, 7 shared page, 2 shared config, 5 VRAM |
| Patches | 406: 264 system calls, 127 TLS reads, 4 region bases, 11 range checks |
| Region bases | Heap `0x00100250`, AUX `0x00101D1C`, MAP `0x00101D30`, VRAM `0x00276F18` |

`tests/test_relocations.py` holds these counts. Three immediates look like range
checks and are left alone: `0x002C3B70`, `0x002C3B7C` and `0x003029DC`.

## Relocation audit

`tools/reviewed_words.py` adds 7 pointers and excludes 247 data words.

| Added slots | Purpose |
| --- | --- |
| `0x53C6AC`, `0x53C6B0` | Update and draw of the Water Temple's currents. Without them rooms 12 and 21 crash |
| `0x12F738` | Default error callback of threads |
| `0x18E6BC`, `0x194CBC`, `0x19B2BC` | Movie decoder |
| `0x4F4A44` | Destructor in a base class table, never seen to be called |

The words excluded are packed small numbers that look like addresses: horse records
at `0x533504`, camera points from `0x543DA0`, condition commands at `0x4E1444`, tables
of halfwords, ends of strings, and the DSP component at `0x55AE00`.

**What is covered.** All 5,718 slots of absolute jump tables and all 1,654 callbacks of
the 431 actor profiles. Of 500 indirect jumps the analyzer could not resolve, 289
have run on the desktop over 40 scenes without a miss. Of the other 211, 102 are in two
more copies of the movie decoder; 109 depend on actor states nobody has reached.

Do not redirect scene entrance 0 to try a room: some scenes then crash in their
cutscene at `0x322694`. Use the scene's own entrance.

## Engine

Places to start from if engine functions are ever replaced:

| Address | Does |
| --- | --- |
| `0x002F29D8` | `DrawElements`, once per draw |
| `0x004AACA0` | Draws a group: material, matrices, attributes |
| `0x0031DCBC`, `0x003177D0` | Begin and end of a run of commands; the write pointer is `[0x0055ACD0]` |
| `0x0013A784` | Loop over the meshes of a room |
| `0x0014E3E0` | Copies recorded draws into the list, double-buffered |
| `0x004AB27C`, `0x0013A52C` | Draw entry of characters, of static models |

`git show 8d9f833:docs/bring-up.md` and `git show 0d9fbc6:docs/engine-hle.md` have
the full evidence, in Chinese.
