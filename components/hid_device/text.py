"""Text fields that change what the USB device calls itself."""

import esphome.codegen as cg
from esphome.components import text
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from . import (
    CONF_HID_DEVICE_ID,
    CONF_MANUFACTURER,
    CONF_PRODUCT_ID,
    CONF_SERIAL_NUMBER,
    CONF_VENDOR_ID,
    HidDevice,
    get_usb_transport,
    hid_device_ns,
    validate_usb_hub,
)

DEPENDENCIES = ["hid_device"]

CONF_PRODUCT_NAME = "product_name"

IdentityText = hid_device_ns.class_("IdentityText", text.Text, cg.Component)
IdentityField = hid_device_ns.enum("IdentityField", is_class=True)

_ID_PATTERN = "[0-9A-Fa-f]{0,4}"
_NAME_PATTERN = "[ -~]{0,30}"
# Key: C++ name, longest text, pattern, icon.
_FIELDS = {
    CONF_VENDOR_ID: (IdentityField.VENDOR_ID, 4, _ID_PATTERN, "mdi:factory"),
    CONF_PRODUCT_ID: (IdentityField.PRODUCT_ID, 4, _ID_PATTERN, "mdi:identifier"),
    CONF_MANUFACTURER: (IdentityField.MANUFACTURER, 30, _NAME_PATTERN, "mdi:factory"),
    CONF_PRODUCT_NAME: (IdentityField.PRODUCT_NAME, 30, _NAME_PATTERN, "mdi:label"),
    CONF_SERIAL_NUMBER: (IdentityField.SERIAL_NUMBER, 30, _NAME_PATTERN, "mdi:numeric"),
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_HID_DEVICE_ID): cv.use_id(HidDevice),
            **{
                cv.Optional(key): text.text_schema(
                    IdentityText, icon=icon, entity_category=ENTITY_CATEGORY_CONFIG, mode="TEXT"
                ).extend(cv.COMPONENT_SCHEMA)
                for key, (_, _, _, icon) in _FIELDS.items()
            },
        }
    ),
    cv.has_at_least_one_key(*_FIELDS),
)

FINAL_VALIDATE_SCHEMA = validate_usb_hub


async def to_code(config: ConfigType) -> None:
    transport = await get_usb_transport(config)
    cg.add_define("USE_HID_DEVICE_IDENTITY_FIELDS")
    for key, (field, length, pattern, _) in _FIELDS.items():
        if (conf := config.get(key)) is None:
            continue
        var = await text.new_text(conf, min_length=0, max_length=length, pattern=pattern)
        await cg.register_component(var, conf)
        cg.add(var.set_parent(transport))
        cg.add(var.set_field(field))
