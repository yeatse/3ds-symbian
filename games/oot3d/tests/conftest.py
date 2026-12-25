import sys
from pathlib import Path

_GAME = Path(__file__).resolve().parents[1]
_COMMON = _GAME.parents[1] / "common"
sys.path[:0] = map(str, (_GAME / "tools", _COMMON / "tools", _COMMON / "tests"))
