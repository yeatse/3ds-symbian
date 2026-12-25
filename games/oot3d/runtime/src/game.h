// What the shared runtime needs to know about this game.
#pragma once

#define GAME_NAME "oot3d"
#define GAME_TAG "OOT3D"  // starts every log line
#define GAME_DIR "E:\\oot3d\\"

// Wide literals from a macro and a string: _LIT and _L only widen the first
// token they are given.
#define WIDE_LIT(name, prefix, text) _LIT(name, prefix text)
#define WIDE_L(prefix, text) _L(prefix text)

namespace ctr {

// Whether threads below the main thread's priority also run below it here.
inline constexpr bool kBackgroundThreads = true;

}  // namespace ctr
