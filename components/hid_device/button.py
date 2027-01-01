"""Buttons for key combinations and media keys, and one that returns the USB identity to the configured values."""

import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv
from esphome.const import (
    CONF_DISABLED_BY_DEFAULT,
    CONF_ICON,
    CONF_ID,
    CONF_KEY,
    CONF_NAME,
    ENTITY_CATEGORY_CONFIG,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import (
    CONF_HID_DEVICE_ID,
    CONF_KEYBOARD,
    CONF_MEDIA_KEYS,
    HidDevice,
    get_usb_transport,
    hid_device_ns,
    validate_usb_hub,
)
from .keys import MEDIA_KEYS, key_combo

DEPENDENCIES = ["hid_device"]

CONF_KEY_COMBOS = "key_combos"
CONF_RESET_IDENTITY = "reset_identity"
CONF_CRASH_WINDOWS = "crash_windows"

KeyComboButton = hid_device_ns.class_("KeyComboButton", button.Button)
MediaKeyButton = hid_device_ns.class_("MediaKeyButton", button.Button)
CrashWindowsButton = hid_device_ns.class_("CrashWindowsButton", button.Button)
ResetIdentityButton = hid_device_ns.class_("ResetIdentityButton", button.Button)

# What an empty `key_combos:` adds.
COMMON_COMBOS = (
    "ctrl+alt+delete",
    "ctrl+shift+esc",
    "alt+tab",
    "alt+f4",
    "shift+enter",
    "shift+f10",
    "ctrl+c",
    "ctrl+v",
    "win+d",
    "win+l",
    "win+r",
)

# For combinations that mean the same almost everywhere.
_COMBO_ICONS = {
    "ctrl+alt+delete": "mdi:shield-lock-outline",
    "ctrl+shift+esc": "mdi:file-tree-outline",
    "alt+tab": "mdi:swap-horizontal",
    "alt+f4": "mdi:close",
    "shift+enter": "mdi:send",
    "shift+f10": "mdi:menu-open",
    "ctrl+c": "mdi:content-copy",
    "ctrl+v": "mdi:content-paste",
    "win+d": "mdi:desktop-classic",
    "win+l": "mdi:account-lock",
    "win+r": "mdi:console-line",
}

_COMBO_SCHEMA = button.button_schema(KeyComboButton, icon="mdi:keyboard").extend(
    {cv.Required(CONF_KEY): key_combo}
)


def _combo(value: object) -> ConfigType:
    if not isinstance(value, dict):
        value = {CONF_KEY: value}
    if icon := _COMBO_ICONS.get(str(value.get(CONF_KEY)).lower().replace(" ", "")):
        value = {CONF_ICON: icon, **value}
    if CONF_KEY in value and CONF_NAME not in value and CONF_ID not in value:
        names = key_combo(value[CONF_KEY]).split("+")
        value = {**value, CONF_NAME: "Press " + "+".join(name.capitalize() for name in names)}
    return _COMBO_SCHEMA(value)


def _combos(value: object) -> list[ConfigType]:
    return cv.ensure_list(_combo)(list(COMMON_COMBOS) if value is None else value)


# What an empty `media_keys:` adds, with icons.
_COMMON_MEDIA_KEYS = {
    "play_pause": "mdi:play-pause",
    "previous": "mdi:skip-previous",
    "next": "mdi:skip-next",
    "stop": "mdi:stop",
    "mute": "mdi:volume-mute",
    "volume_down": "mdi:volume-minus",
    "volume_up": "mdi:volume-plus",
}
_MEDIA_ICONS = {
    **_COMMON_MEDIA_KEYS,
    "play": "mdi:play",
    "pause": "mdi:pause",
    "brightness_up": "mdi:brightness-7",
    "brightness_down": "mdi:brightness-5",
    "calculator": "mdi:calculator",
    "browser_home": "mdi:home",
    "mail": "mdi:email",
    "sleep": "mdi:power-sleep",
    "power": "mdi:power",
}

_MEDIA_SCHEMA = button.button_schema(MediaKeyButton).extend(
    {cv.Required(CONF_KEY): cv.one_of(*sorted(MEDIA_KEYS), lower=True)}
)


def _media_key(value: object) -> ConfigType:
    if not isinstance(value, dict):
        value = {CONF_KEY: value}
    key = str(value.get(CONF_KEY)).lower()
    if key in _MEDIA_ICONS:
        value = {CONF_ICON: _MEDIA_ICONS[key], **value}
        if CONF_NAME not in value and CONF_ID not in value:
            value[CONF_NAME] = "Media " + key.replace("_", " ")
    return _MEDIA_SCHEMA(value)


def _media_keys(value: object) -> list[ConfigType]:
    return cv.ensure_list(_media_key)(list(_COMMON_MEDIA_KEYS) if value is None else value)


_CRASH_SCHEMA = button.button_schema(
    CrashWindowsButton, icon="mdi:alert-octagon", entity_category=ENTITY_CATEGORY_CONFIG
)


def _crash_windows(value: object) -> ConfigType:
    """Hidden in Home Assistant until somebody enables it: a press loses all unsaved work."""
    if isinstance(value, dict):
        value = {CONF_DISABLED_BY_DEFAULT: True, **value}
    return _CRASH_SCHEMA(value)


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_HID_DEVICE_ID): cv.use_id(HidDevice),
            cv.Optional(CONF_KEY_COMBOS): _combos,
            cv.Optional(CONF_MEDIA_KEYS): _media_keys,
            cv.Optional(CONF_CRASH_WINDOWS): _crash_windows,
            cv.Optional(CONF_RESET_IDENTITY): button.button_schema(
                ResetIdentityButton, icon="mdi:restore", entity_category=ENTITY_CATEGORY_CONFIG
            ),
        }
    ),
    cv.has_at_least_one_key(
        CONF_KEY_COMBOS, CONF_MEDIA_KEYS, CONF_CRASH_WINDOWS, CONF_RESET_IDENTITY
    ),
)


def _final_validate(config: ConfigType) -> None:
    full = fv.full_config.get()
    hub = next(hub for hub in full["hid_device"] if hub[CONF_ID] == config[CONF_HID_DEVICE_ID])
    if (CONF_KEY_COMBOS in config or CONF_CRASH_WINDOWS in config) and CONF_KEYBOARD not in hub:
        raise cv.Invalid("Buttons for keys need 'keyboard:' in the hid_device")
    if CONF_MEDIA_KEYS in config and CONF_MEDIA_KEYS not in hub:
        raise cv.Invalid("Buttons for media keys need 'media_keys:' in the hid_device")
    if CONF_RESET_IDENTITY in config:
        validate_usb_hub(config)
        if not any(item.get("platform") == "hid_device" for item in full.get("text") or []):
            raise cv.Invalid("This button needs identity fields: 'text: - platform: hid_device'")


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_HID_DEVICE_ID])
    for conf in config.get(CONF_KEY_COMBOS, []):
        var = await button.new_button(conf)
        cg.add(var.set_parent(hub))
        cg.add(var.set_combo(conf[CONF_KEY]))
    for conf in config.get(CONF_MEDIA_KEYS, []):
        var = await button.new_button(conf)
        cg.add(var.set_parent(hub))
        cg.add(var.set_key(conf[CONF_KEY]))
    if conf := config.get(CONF_CRASH_WINDOWS):
        var = await button.new_button(conf)
        cg.add(var.set_parent(hub))
    if conf := config.get(CONF_RESET_IDENTITY):
        var = await button.new_button(conf)
        cg.add(var.set_parent(await get_usb_transport(config)))
