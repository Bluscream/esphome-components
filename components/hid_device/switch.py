"""Switches that plug functions in and out, and one that presses the keys to enter a BIOS."""

import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TIMEOUT, CONF_TYPE, ENTITY_CATEGORY_CONFIG
from esphome.core import TimePeriod
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import (
    CONF_HID_DEVICE_ID,
    CONF_KEYBOARD,
    CONF_TRANSPORT,
    CPP_FUNCTIONS,
    TRANSPORT_BLE,
    HidDevice,
    hid_device_ns,
)
from .descriptors import Function
from .keys import key_combo

DEPENDENCIES = ["hid_device"]

CONF_ENTER_BIOS = "enter_bios"
CONF_KEYS = "keys"
CONF_PRESS_EVERY = "press_every"

PlugSwitch = hid_device_ns.class_("PlugSwitch", switch.Switch, cg.Component)

BiosSwitch = hid_device_ns.class_("BiosSwitch", switch.Switch, cg.Component)

# Delete: most mainboards; F2: Dell, Acer, ASUS, Lenovo; F1: ThinkPad; F10: HP.
BIOS_KEYS = ["delete", "f2", "f1", "f10"]

_BIOS_SCHEMA = (
    # Always off after a restart of the ESP, so without a restore mode to choose.
    switch.switch_schema(BiosSwitch, icon="mdi:chip", default_restore_mode="ALWAYS_OFF")
    .extend(
        {
            cv.Optional(CONF_KEYS, default=BIOS_KEYS): cv.All(
                cv.ensure_list(key_combo), cv.Length(min=1)
            ),
            cv.Optional(CONF_PRESS_EVERY, default="200ms"): cv.All(
                cv.positive_time_period_milliseconds, cv.Range(min=TimePeriod(milliseconds=50))
            ),
            cv.Optional(CONF_TIMEOUT, default="5min"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=TimePeriod(seconds=1), max=TimePeriod(hours=1)),
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)

_ICONS = {
    Function.KEYBOARD: "mdi:keyboard",
    Function.MOUSE: "mdi:mouse",
    Function.MEDIA: "mdi:play",
    Function.GAMEPAD: "mdi:controller",
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_HID_DEVICE_ID): cv.use_id(HidDevice),
            **{
                cv.Optional(function.value): switch.switch_schema(
                    PlugSwitch,
                    icon=_ICONS[function],
                    entity_category=ENTITY_CATEGORY_CONFIG,
                    default_restore_mode="RESTORE_DEFAULT_ON",
                ).extend(cv.COMPONENT_SCHEMA)
                for function in Function
            },
            cv.Optional(CONF_ENTER_BIOS): _BIOS_SCHEMA,
        }
    ),
    cv.has_at_least_one_key(*(function.value for function in Function), CONF_ENTER_BIOS),
)


def _final_validate(config: ConfigType) -> None:
    hubs = fv.full_config.get()["hid_device"]
    hub = next(item for item in hubs if item[CONF_ID] == config[CONF_HID_DEVICE_ID])
    if hub[CONF_TRANSPORT][CONF_TYPE] == TRANSPORT_BLE:
        raise cv.Invalid(
            "These switches need USB. Computers remember what a paired Bluetooth device consists of, "
            "so parts of it cannot come and go."
        )
    if CONF_ENTER_BIOS in config and CONF_KEYBOARD not in hub:
        raise cv.Invalid("'enter_bios' needs 'keyboard:' in the hid_device", path=[CONF_ENTER_BIOS])
    for function in Function:
        if function.value in config and function.value not in hub:
            raise cv.Invalid(
                f"This switch needs '{function.value}:' in the hid_device", path=[function.value]
            )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_HID_DEVICE_ID])
    for function in Function:
        if (conf := config.get(function.value)) is None:
            continue
        var = await switch.new_switch(conf)
        await cg.register_component(var, conf)
        cg.add(var.set_parent(hub))
        cg.add(var.set_function(CPP_FUNCTIONS[function]))
    if (conf := config.get(CONF_ENTER_BIOS)) is not None:
        var = await switch.new_switch(conf)
        await cg.register_component(var, conf)
        cg.add(var.set_parent(hub))
        cg.add(var.set_timing(conf[CONF_PRESS_EVERY], conf[CONF_TIMEOUT]))
        for key in conf[CONF_KEYS]:
            cg.add(var.add_key(key))
