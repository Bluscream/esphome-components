"""Buttons for key combinations, and one that returns the USB identity to the configured values."""

import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv
from esphome.const import CONF_ICON, CONF_ID, CONF_KEY, CONF_NAME, ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import (
    CONF_HID_DEVICE_ID,
    CONF_KEYBOARD,
    HidDevice,
    get_usb_transport,
    hid_device_ns,
    validate_usb_hub,
)
from .keys import key_combo

DEPENDENCIES = ["hid_device"]

CONF_KEY_COMBOS = "key_combos"
CONF_RESET_IDENTITY = "reset_identity"

KeyComboButton = hid_device_ns.class_("KeyComboButton", button.Button)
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


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_HID_DEVICE_ID): cv.use_id(HidDevice),
            cv.Optional(CONF_KEY_COMBOS): _combos,
            cv.Optional(CONF_RESET_IDENTITY): button.button_schema(
                ResetIdentityButton, icon="mdi:restore", entity_category=ENTITY_CATEGORY_CONFIG
            ),
        }
    ),
    cv.has_at_least_one_key(CONF_KEY_COMBOS, CONF_RESET_IDENTITY),
)


def _final_validate(config: ConfigType) -> None:
    full = fv.full_config.get()
    if CONF_KEY_COMBOS in config:
        hub = next(hub for hub in full["hid_device"] if hub[CONF_ID] == config[CONF_HID_DEVICE_ID])
        if CONF_KEYBOARD not in hub:
            raise cv.Invalid("Buttons for keys need 'keyboard:' in the hid_device")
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
    if conf := config.get(CONF_RESET_IDENTITY):
        var = await button.new_button(conf)
        cg.add(var.set_parent(await get_usb_transport(config)))
