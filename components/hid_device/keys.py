"""Names of keys, checked before anything is compiled."""

import esphome.config_validation as cv

# The same names as in keymap.cpp; a test compares the two.
MODIFIERS = frozenset(("ctrl", "control", "shift", "alt", "gui", "win", "super", "altgr"))
KEYS = frozenset(
    "enter return esc escape backspace tab space minus plus capslock print sysrq scrolllock pause insert "
    "ins home pageup pgup delete del end pagedown pgdn right left down up numlock kp_divide kp_multiply "
    "kp_minus kp_plus kp_enter menu".split()
)

MEDIA_KEYS = frozenset(
    "play_pause play pause stop next previous volume_up volume_down mute brightness_up brightness_down "
    "calculator browser_home mail sleep power".split()
)


def _is_key(name: str) -> bool:
    if name in KEYS or (len(name) == 1 and name.isascii() and name.isalnum()):
        return True
    if name.startswith("0x"):
        try:
            return 0 < int(name[2:], 16) <= 0xFF
        except ValueError:
            return False
    return name.startswith("f") and name[1:].isdecimal() and 1 <= int(name[1:]) <= 12


def key_combo(value: object) -> str:
    """Like `ctrl+alt+delete`: any number of modifiers and at most one other key."""
    combo = cv.string_strict(value).lower().replace(" ", "")
    others = [name for name in combo.split("+") if name not in MODIFIERS]
    if len(others) > 1:
        raise cv.Invalid(f"'{value}' has more than one key next to ctrl, shift, alt, altgr and win")
    if others and not _is_key(others[0]):
        raise cv.Invalid(f"'{others[0]}' is not the name of a key")
    return combo
