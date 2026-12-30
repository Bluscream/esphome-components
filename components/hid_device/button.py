"""A button that returns all identity fields to the configured values."""

import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_HID_DEVICE_ID, HidDevice, get_usb_transport, hid_device_ns, validate_usb_hub

DEPENDENCIES = ["hid_device"]

CONF_RESET_IDENTITY = "reset_identity"

ResetIdentityButton = hid_device_ns.class_("ResetIdentityButton", button.Button)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_HID_DEVICE_ID): cv.use_id(HidDevice),
        cv.Required(CONF_RESET_IDENTITY): button.button_schema(
            ResetIdentityButton, icon="mdi:restore", entity_category=ENTITY_CATEGORY_CONFIG
        ),
    }
)


def _final_validate(config: ConfigType) -> None:
    validate_usb_hub(config)
    texts = fv.full_config.get().get("text") or []
    if not any(item.get("platform") == "hid_device" for item in texts):
        raise cv.Invalid("This button needs identity fields: 'text: - platform: hid_device'")


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = await button.new_button(config[CONF_RESET_IDENTITY])
    cg.add(var.set_parent(await get_usb_transport(config)))
