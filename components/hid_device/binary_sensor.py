"""Whether a computer uses the HID device."""

import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_ID, DEVICE_CLASS_CONNECTIVITY
from esphome.types import ConfigType

from . import CONF_HID_DEVICE_ID, HidDevice

DEPENDENCIES = ["hid_device"]

CONFIG_SCHEMA = binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_CONNECTIVITY).extend(
    {cv.GenerateID(CONF_HID_DEVICE_ID): cv.use_id(HidDevice)}
)


async def to_code(config: ConfigType) -> None:
    var = await binary_sensor.new_binary_sensor(config)
    hub = await cg.get_variable(config[CONF_HID_DEVICE_ID])
    cg.add(var.publish_initial_state(False))
    cg.add(
        cg.RawExpression(
            f"{hub}->add_on_connection_callback([](bool connected) {{ {config[CONF_ID]}->publish_state(connected); }})"
        )
    )
