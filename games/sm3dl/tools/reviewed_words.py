"""Words of code.bin reviewed by hand; codebin/reviewed.py applies them.

All addresses are original VAs. Keep only audited words, never exclude an
entire mixed table.
"""

CODE_SHA256 = "11ca2f6fa7e8b9553737830899787e7236f4fdbf8b96ed03c99fbe6a8939b37d"

# Slot -> function entry the heuristics miss.
CALLBACKS: dict[int, int] = {}

# Reason -> data words that only look like image pointers.
DATA_GROUPS: dict[str, tuple[int, ...]] = {
    "byte lookup lists": (0x3A54AC, 0x3A54DC, 0x3A550C),
    "sine and reciprocal halfwords": (0x3AE99C, 0x3AE9B0),
    "packed byte records": (0x3B7688, 0x3B77D8, 0x3B7838),
    "string bytes": (0x3DE570,),
}
