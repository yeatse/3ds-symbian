"""Hand-reviewed relocation sites that override the analyzer heuristics.

All addresses are original VAs of the image named by CODE_SHA256. Keep only
audited words, never exclude an entire mixed table.
"""

import hashlib

CODE_SHA256 = "11ca2f6fa7e8b9553737830899787e7236f4fdbf8b96ed03c99fbe6a8939b37d"
CALLBACK_REASON = "reviewed indirect call target"
DATA_REASON = "reviewed data: "

# Slot -> function entry the heuristics miss.
CALLBACKS: dict[int, int] = {}

# Reason -> data words that only look like image pointers.
DATA_GROUPS: dict[str, tuple[int, ...]] = {
    "byte lookup lists": (0x3A54AC, 0x3A54DC, 0x3A550C),
    "sine and reciprocal halfwords": (0x3AE99C, 0x3AE9B0),
    "packed byte records": (0x3B7688, 0x3B77D8, 0x3B7838),
    "string bytes": (0x3DE570,),
}

DATA = {addr: group for group, slots in DATA_GROUPS.items() for addr in slots}


def matches(image: bytes) -> bool:
    """Return whether the reviewed addresses apply to this exact image."""
    return hashlib.sha256(image).hexdigest() == CODE_SHA256
