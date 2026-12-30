"""Switches that plug the keyboard, mouse, media keys or gamepad in and out."""

import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TYPE, ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import (
    CONF_HID_DEVICE_ID,
    CONF_TRANSPORT,
    CPP_FUNCTIONS,
    TRANSPORT_BLE,
    HidDevice,
    hid_device_ns,
)
from .descriptors import Function

DEPENDENCIES = ["hid_device"]

PlugSwitch = hid_device_ns.class_("PlugSwitch", switch.Switch, cg.Component)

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
        }
    ),
    cv.has_at_least_one_key(*(function.value for function in Function)),
)


def _final_validate(config: ConfigType) -> None:
    hubs = fv.full_config.get()["hid_device"]
    hub = next(item for item in hubs if item[CONF_ID] == config[CONF_HID_DEVICE_ID])
    if hub[CONF_TRANSPORT][CONF_TYPE] == TRANSPORT_BLE:
        raise cv.Invalid(
            "These switches need USB. Computers remember what a paired Bluetooth device consists of, "
            "so parts of it cannot come and go."
        )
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
