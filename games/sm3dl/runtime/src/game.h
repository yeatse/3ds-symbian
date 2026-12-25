// What the shared runtime needs to know about this game.
#pragma once

#define GAME_NAME "sm3dl"
#define GAME_TAG "SM3DL"  // starts every log line
#define GAME_DIR "E:\\sm3dl\\"

// Wide literals from a macro and a string: _LIT and _L only widen the first
// token they are given.
#define WIDE_LIT(name, prefix, text) _LIT(name, prefix text)
#define WIDE_L(prefix, text) _L(prefix text)

namespace ctr {

// Whether threads below the main thread's priority also run below it here. The
// loaders do on the 3DS, where the main thread idles in every frame. Here the
// main and GPU threads can use the whole core and would starve them.
inline constexpr bool kBackgroundThreads = false;

}  // namespace ctr
