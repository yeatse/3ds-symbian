"""Hand-reviewed relocation sites that override the analyzer heuristics.

Each game keeps its own in games/<game>/tools/reviewed_words.py: the hash of
the image they hold for, function pointers the heuristics miss, and data words
that only look like image pointers.
"""

import hashlib
import runpy
from dataclasses import dataclass, field
from pathlib import Path

GAMES = Path(__file__).resolve().parents[3] / "games"
CALLBACK_REASON = "reviewed indirect call target"
DATA_REASON = "reviewed data: "


@dataclass
class Reviewed:
    """The reviewed words of one image."""

    game: str | None = None  # directory below games/
    callbacks: dict[int, int] = field(default_factory=dict)  # slot -> entry
    data: dict[int, str] = field(default_factory=dict)  # address -> reason
    # False keeps two rules off that came after the image's result was audited:
    # `svc; bx lr` is patched at the SVC, and unaligned words that address no
    # string are data.
    late_rules: bool = True


def load(game: str) -> tuple[str, Reviewed]:
    """Return the image hash a game's words hold for, and the words."""
    words = runpy.run_path(str(GAMES / game / "tools/reviewed_words.py"))
    data = {a: why for why, slots in words["DATA_GROUPS"].items() for a in slots}
    late_rules = words.get("LATE_RULES", True)
    return words["CODE_SHA256"], Reviewed(game, words["CALLBACKS"], data, late_rules)


def for_image(image: bytes) -> Reviewed:
    """Return the words of the game this exact image belongs to, if any."""
    digest = hashlib.sha256(image).hexdigest()
    for path in sorted(GAMES.glob("*/tools/reviewed_words.py")):
        sha256, words = load(path.parents[1].name)
        if sha256 == digest:
            return words
    return Reviewed()
