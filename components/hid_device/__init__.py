"""Keyboard, mouse, media keys and gamepad for a computer, over USB or Bluetooth LE.

Only the selected transport and functions are compiled in.
"""

from __future__ import annotations

from dataclasses import replace
from itertools import combinations
import logging

from esphome import automation
import esphome.codegen as cg
from esphome.components import esp32, esp32_ble, logger
from esphome.components.esp32 import (
    VARIANT_ESP32,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    add_idf_component,
    add_idf_sdkconfig_option,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_BUTTON,
    CONF_ID,
    CONF_KEY,
    CONF_NAME,
    CONF_ON_CONNECT,
    CONF_ON_DISCONNECT,
    CONF_TEXT,
    CONF_TYPE,
    CONF_VALUE,
)
from esphome.core import CORE, ID, TimePeriod
import esphome.final_validate as fv
from esphome.types import ConfigType

from .descriptors import (
    REPORT_IDS,
    REPORT_SIZES,
    XBOX_BLE_INPUT_SIZE,
    XBOX_BLE_OUTPUT_SIZE,
    XINPUT_VENDOR_CODE,
    DescriptorError,
    Function,
    Pad,
    UsbDescriptors,
    UsbIdentity,
    ble_report_map,
    interfaces_for,
    usb_descriptors,
)

_LOGGER = logging.getLogger(__name__)

DOMAIN = "hid_device"
MULTI_CONF = True

CONF_ALLOW_UNENCRYPTED_API = "allow_unencrypted_api"
CONF_AXIS = "axis"
CONF_BIOS = "bios"
CONF_DM_PIN = "dm_pin"
CONF_DP_PIN = "dp_pin"
CONF_DURATION = "duration"
CONF_GAMEPAD = "gamepad"
CONF_HID_DEVICE_ID = "hid_device_id"
CONF_KEY_DELAY = "key_delay"
CONF_KEYBOARD = "keyboard"
CONF_LAYOUT = "layout"
CONF_MANUFACTURER = "manufacturer"
CONF_MEDIA_KEYS = "media_keys"
CONF_MOUSE = "mouse"
CONF_PASSKEY = "passkey"
CONF_PRODUCT_ID = "product_id"
CONF_PULLUP_PIN = "pullup_pin"
CONF_RELEASE_ON_NETWORK_LOSS = "release_on_network_loss"
CONF_RESTART_ON_NETWORK_LOSS = "restart_on_network_loss"
CONF_SERIAL_NUMBER = "serial_number"
CONF_TRACE = "trace"
CONF_TRANSPORT = "transport"
CONF_TRANSPORT_ID = "transport_id"
CONF_VENDOR_ID = "vendor_id"
CONF_WHEEL = "wheel"
CONF_X = "x"
CONF_Y = "y"

TRANSPORT_SOFT_USB = "soft_usb"
TRANSPORT_USB = "usb"
TRANSPORT_BLE = "ble"

hid_device_ns = cg.esphome_ns.namespace("hid_device")
HidDevice = hid_device_ns.class_("HidDevice", cg.Component)
Transport = hid_device_ns.class_("Transport")
SoftUsbTransport = hid_device_ns.class_("SoftUsbTransport", Transport)
NativeUsbTransport = hid_device_ns.class_("NativeUsbTransport", Transport)
BleTransport = hid_device_ns.class_("BleTransport", Transport)
CppFunction = hid_device_ns.enum("Function", is_class=True)
PadFormat = hid_device_ns.enum("PadFormat", is_class=True)
Layout = hid_device_ns.enum("Layout", is_class=True)

LAYOUTS = {"us": Layout.US, "de": Layout.DE}

CPP_FUNCTIONS = {
    Function.KEYBOARD: CppFunction.KEYBOARD,
    Function.MOUSE: CppFunction.MOUSE,
    Function.MEDIA: CppFunction.MEDIA,
    Function.GAMEPAD: CppFunction.GAMEPAD,
}

# Pins that can drive, have no job at boot and share one GPIO register.
_SOFT_USB_PINS = {
    "esp32": (4, 13, 14, 16, 17, 18, 19, 21, 22, 23, 25, 26, 27),
    "esp8266": (4, 5, 12, 13, 14),
}
_SOFT_USB_DEFAULT_PINS = {
    "esp32": {CONF_DM_PIN: 21, CONF_DP_PIN: 22, CONF_PULLUP_PIN: 23},
    "esp8266": {CONF_DM_PIN: 4, CONF_DP_PIN: 5, CONF_PULLUP_PIN: 14},  # D2, D1, D5
}
_D1_MINI_PINS = {"D1": 5, "D2": 4, "D5": 14, "D6": 12, "D7": 13}

_APPEARANCES = {Function.KEYBOARD: 0x03C1, Function.MOUSE: 0x03C2, Function.GAMEPAD: 0x03C4}

_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_CONNECT,
        "add_on_connection_callback",
        forwarder=automation.TriggerOnTrueForwarder,
    ),
    automation.CallbackAutomation(
        CONF_ON_DISCONNECT,
        "add_on_connection_callback",
        forwarder=automation.TriggerOnFalseForwarder,
    ),
)


# --- schema ---


def _soft_usb_pin(value: object) -> int:
    _soft_usb_chip({})
    allowed = _SOFT_USB_PINS[CORE.target_platform]
    if isinstance(value, str):
        value = value.upper().removeprefix("GPIO")
        if CORE.is_esp8266:
            value = _D1_MINI_PINS.get(value, value)
    return cv.one_of(*allowed, int=True)(value)


def _soft_usb_pins(config: ConfigType) -> ConfigType:
    config = {**_SOFT_USB_DEFAULT_PINS[CORE.target_platform], **config}
    if len({config[key] for key in (CONF_DM_PIN, CONF_DP_PIN, CONF_PULLUP_PIN)}) != 3:
        raise cv.Invalid("dm_pin, dp_pin and pullup_pin must be three different pins")
    return config


def _soft_usb_chip(config: ConfigType) -> ConfigType:
    if CORE.is_esp8266:
        return config
    if CORE.is_esp32 and esp32.get_esp32_variant() == VARIANT_ESP32:
        return config
    raise cv.Invalid(
        "'soft_usb' is for the ESP8266 and the classic ESP32. ESP32-S2 and S3 have USB hardware: "
        "use 'type: usb'. Other chips can only use 'type: ble'."
    )


def _usb_chip(config: ConfigType) -> ConfigType:
    if CORE.is_esp32 and esp32.get_esp32_variant() in (VARIANT_ESP32S2, VARIANT_ESP32S3):
        return config
    raise cv.Invalid(
        "'usb' needs the USB hardware of an ESP32-S2 or S3. For an ESP8266 or a classic ESP32 use "
        "'type: soft_usb', for an ESP32-C3 'type: ble'."
    )


def _ble_chip(config: ConfigType) -> ConfigType:
    if CORE.is_esp32 and esp32.get_esp32_variant() != VARIANT_ESP32S2:
        return config
    raise cv.Invalid("The ESP8266 and the ESP32-S2 have no Bluetooth")


def _usb_name(value: object) -> str:
    value = cv.All(cv.string_strict, cv.Length(1, 30))(value)
    if not (value.isascii() and value.isprintable()):
        raise cv.Invalid("USB names can only have plain ASCII characters")
    return value


_USB_NUMBER = cv.All(cv.hex_uint16_t, cv.Range(min=1))

_USB_IDS = {
    cv.Optional(CONF_NAME, default="ESPHome HID"): _usb_name,
    cv.Optional(CONF_MANUFACTURER, default="ESPHome"): _usb_name,
    cv.Optional(CONF_SERIAL_NUMBER): _usb_name,
    cv.Optional(CONF_VENDOR_ID): _USB_NUMBER,
    cv.Optional(CONF_PRODUCT_ID): _USB_NUMBER,
}

_TRANSPORT_SCHEMA = cv.typed_schema(
    {
        TRANSPORT_SOFT_USB: cv.All(
            cv.Schema(
                {
                    cv.GenerateID(CONF_TRANSPORT_ID): cv.declare_id(SoftUsbTransport),
                    cv.Optional(CONF_DM_PIN): _soft_usb_pin,
                    cv.Optional(CONF_DP_PIN): _soft_usb_pin,
                    cv.Optional(CONF_PULLUP_PIN): _soft_usb_pin,
                    cv.Optional(CONF_TRACE, default=False): cv.boolean,
                    **_USB_IDS,
                }
            ),
            _soft_usb_chip,
            _soft_usb_pins,
        ),
        TRANSPORT_USB: cv.All(
            cv.Schema(
                {
                    cv.GenerateID(CONF_TRANSPORT_ID): cv.declare_id(NativeUsbTransport),
                    **_USB_IDS,
                }
            ),
            _usb_chip,
            cv.only_with_framework("esp-idf"),
        ),
        TRANSPORT_BLE: cv.All(
            cv.Schema(
                {
                    cv.GenerateID(CONF_TRANSPORT_ID): cv.declare_id(BleTransport),
                    cv.GenerateID(esp32_ble.CONF_BLE_ID): cv.use_id(esp32_ble.ESP32BLE),
                    cv.Optional(CONF_PASSKEY): cv.int_range(min=0, max=999999),
                }
            ),
            _ble_chip,
            cv.requires_component("esp32_ble"),
            cv.only_with_framework("esp-idf"),
        ),
    }
)


def _optional_section(schema: dict) -> object:
    """A section that may be written without content (`mouse:`)."""
    validator = cv.Schema(schema)

    def validate(value: object) -> ConfigType:
        return validator({} if value is None else value)

    return validate


def _functions(config: ConfigType) -> frozenset[Function]:
    return frozenset(function for function in Function if function.value in config)


def _pad(config: ConfigType) -> Pad:
    return Pad(config.get(CONF_GAMEPAD, {}).get(CONF_TYPE, Pad.GENERIC.value))


def _usb_descriptors(config: ConfigType, functions: frozenset[Function]) -> UsbDescriptors:
    low_speed = config[CONF_TRANSPORT][CONF_TYPE] == TRANSPORT_SOFT_USB
    boot_mouse = config.get(CONF_MOUSE, {}).get(CONF_BIOS, True)
    pad = _pad(config)
    interfaces = interfaces_for(functions, pad=pad, boot_mouse=boot_mouse)
    if low_speed:
        # Shared numbers for HID devices from the V-USB project; they ask for textual names.
        identity = UsbIdentity(0x16C0, 0x27DB if Function.KEYBOARD in functions else 0x27D9)
    elif Function.GAMEPAD in functions and pad is Pad.XBOX and len(functions) == 1:
        # Windows recognises a wired Xbox 360 controller by these numbers.
        identity = UsbIdentity(0x045E, 0x028E, 0xFF, 0x0200, 0x0114)
    elif Function.GAMEPAD in functions and pad is Pad.XBOX:
        # With 028E Windows would take the whole device for a controller and lose the keyboard.
        identity = UsbIdentity(0x045E, 0x0290, 0, 0x0200)
    elif Function.GAMEPAD in functions and pad is Pad.PLAYSTATION:
        identity = UsbIdentity(0x054C, 0x09CC, 0, 0x0200, 0x0100)
    else:
        identity = UsbIdentity(0x303A, 0x4004, 0, 0x0200)
    transport = config[CONF_TRANSPORT]
    identity = replace(
        identity,
        vendor=transport.get(CONF_VENDOR_ID, identity.vendor),
        product=transport.get(CONF_PRODUCT_ID, identity.product),
    )
    return usb_descriptors(interfaces, identity, low_speed=low_speed)


def _soft_usb_space_error(functions: frozenset[Function]) -> cv.Invalid:
    return cv.Invalid(
        "USB in software has room for two interfaces, and a keyboard and a mouse that work in the "
        "BIOS take one each. Either remove "
        f"{' and '.join(sorted(functions & {Function.MEDIA, Function.GAMEPAD}))}, or set "
        "'bios: false' under 'mouse' so that the mouse shares an interface with them (it then "
        "works in the operating system but not in every BIOS)."
    )


def _validate_combination(config: ConfigType) -> ConfigType:
    functions = _functions(config)
    if not functions:
        raise cv.Invalid("Select at least one of 'keyboard', 'mouse', 'media_keys' and 'gamepad'")
    transport = config[CONF_TRANSPORT][CONF_TYPE]
    try:
        if transport == TRANSPORT_BLE:
            ble_report_map(functions, pad=_pad(config))
            return config
        if transport == TRANSPORT_SOFT_USB:
            if _pad(config) is not Pad.GENERIC:
                raise cv.Invalid(
                    f"The '{_pad(config).value}' gamepad needs full-speed USB, and USB in software "
                    "is low speed (8 bytes per packet). Use 'type: generic', or an ESP32-S3.",
                    path=[CONF_GAMEPAD, CONF_TYPE],
                )
            boot_mouse = config.get(CONF_MOUSE, {}).get(CONF_BIOS, True)
            if len(interfaces_for(functions, pad=Pad.GENERIC, boot_mouse=boot_mouse)) > 2:
                raise _soft_usb_space_error(functions)
        _usb_descriptors(config, functions)
    except DescriptorError as err:
        raise cv.Invalid(str(err)) from err
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(HidDevice),
            cv.Required(CONF_TRANSPORT): _TRANSPORT_SCHEMA,
            cv.Optional(CONF_KEYBOARD): _optional_section(
                {cv.Optional(CONF_LAYOUT, default="us"): cv.enum(LAYOUTS, lower=True)}
            ),
            cv.Optional(CONF_MOUSE): _optional_section(
                {cv.Optional(CONF_BIOS, default=True): cv.boolean}
            ),
            cv.Optional(CONF_MEDIA_KEYS): _optional_section({}),
            cv.Optional(CONF_GAMEPAD): _optional_section(
                {
                    cv.Optional(CONF_TYPE, default=Pad.GENERIC.value): cv.one_of(
                        *(pad.value for pad in Pad), lower=True
                    )
                }
            ),
            cv.Optional(CONF_KEY_DELAY, default="20ms"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(max=TimePeriod(milliseconds=1000)),
            ),
            cv.Optional(CONF_RELEASE_ON_NETWORK_LOSS, default=True): cv.boolean,
            cv.Optional(CONF_RESTART_ON_NETWORK_LOSS): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=TimePeriod(minutes=1), max=TimePeriod(hours=24)),
            ),
            cv.Optional(CONF_ALLOW_UNENCRYPTED_API, default=False): cv.boolean,
            cv.Optional(CONF_ON_CONNECT): automation.validate_automation({}),
            cv.Optional(CONF_ON_DISCONNECT): automation.validate_automation({}),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(["esp32", "esp8266"]),
    _validate_combination,
)


# --- checks against the rest of the configuration ---


def _check_security(config: ConfigType, full: ConfigType) -> None:
    api = full.get("api")
    if api is not None and "encryption" not in api and not config[CONF_ALLOW_UNENCRYPTED_API]:
        raise cv.Invalid(
            "This device can type on a computer, so its API has to be encrypted: add "
            "'encryption: key: ...' under 'api:' (or set 'allow_unencrypted_api: true' here)"
        )
    if any(
        ota.get("platform") == "esphome" and not (ota.get("password") or ota.get("encryption"))
        for ota in full.get("ota") or []
    ):
        _LOGGER.warning(
            "hid_device: 'ota' has no 'password'. Anyone in the network can install a firmware that "
            "types on your computer."
        )
    web_server = full.get("web_server")
    if web_server is not None and "auth" not in web_server:
        _LOGGER.warning(
            "hid_device: 'web_server' has no 'auth'. Anyone in the network can use every button and "
            "text field that this configuration connects to the keyboard."
        )


# Components of ESPHome that attach GPIO interrupts without an `interrupt_pin` option.
_INTERRUPT_USERS = frozenset(
    (
        "ac_dimmer",
        "duty_cycle",
        "hdmi_cec",
        "lightwaverf",
        "pulse_counter",
        "pulse_meter",
        "pulse_width",
        "remote_receiver",
        "rotary_encoder",
        "tx20",
        "ultrasonic",
        "wiegand",
        "zyaura",
    )
)


def _uses_gpio_interrupt(value: object) -> bool:
    """Whether any part of a configuration attaches a GPIO interrupt."""
    if isinstance(value, dict):
        if "interrupt_pin" in value or value.get("platform") in _INTERRUPT_USERS:
            return True
        if value.get("platform") == "gpio" and value.get("use_interrupt"):
            return True
        return any(_uses_gpio_interrupt(item) for item in value.values())
    if isinstance(value, list):
        return any(_uses_gpio_interrupt(item) for item in value)
    return False


def _check_soft_usb(config: ConfigType, full: ConfigType) -> None:
    if CORE.is_esp8266:
        others = {key: full[key] for key in full if key != DOMAIN}
        if not _INTERRUPT_USERS.isdisjoint(others) or _uses_gpio_interrupt(others):
            raise cv.Invalid(
                "Software USB on the ESP8266 needs the GPIO interrupt for itself. Set "
                "'use_interrupt: false' on GPIO binary sensors, and remove 'interrupt_pin' options and "
                "components that measure or receive pulses."
            )
        return
    frequency = str(full["esp32"].get("cpu_frequency", "")).upper()
    if frequency != "240MHZ":
        raise cv.Invalid("Software USB needs 'cpu_frequency: 240MHz' under 'esp32'")
    if "esp32_ble" in full:
        raise cv.Invalid(
            "Software USB takes the second processor core of the ESP32 for itself, and Bluetooth "
            "next to it is not supported. Use one of the two, or an ESP32-S3 for both."
        )


def _check_usb(full: ConfigType) -> None:
    for other in ("tinyusb", "usb_host"):
        if other in full:
            raise cv.Invalid(f"'{other}' uses the same USB hardware; remove it")
    if logger.configured_hardware_uart() in (logger.USB_CDC, logger.USB_SERIAL_JTAG):
        raise cv.Invalid(
            "'logger' uses the USB port that becomes the keyboard. Set 'hardware_uart: UART0' "
            "under 'logger' (the socket marked UART or COM on boards with two sockets)."
        )


def _check_ble(full: ConfigType) -> None:
    for other in ("esp32_ble_server", "esp32_improv"):
        if other in full:
            raise cv.Invalid(f"'{other}' cannot be combined with a Bluetooth HID device")
    if "bluetooth_proxy" in full or "esp32_ble_tracker" in full:
        _LOGGER.warning(
            "hid_device: scanning for Bluetooth devices takes radio time from the keyboard, mouse "
            "or gamepad; expect delays"
        )


# What an action needs its hid_device to be configured with.
_ACTION_NEEDS = {
    "type": CONF_KEYBOARD,
    "press": CONF_KEYBOARD,
    "key_down": CONF_KEYBOARD,
    "key_up": CONF_KEYBOARD,
    "move": CONF_MOUSE,
    "click": CONF_MOUSE,
    "mouse_down": CONF_MOUSE,
    "mouse_up": CONF_MOUSE,
    "media": CONF_MEDIA_KEYS,
    "gamepad_press": CONF_GAMEPAD,
    "gamepad_down": CONF_GAMEPAD,
    "gamepad_up": CONF_GAMEPAD,
    "gamepad_axis": CONF_GAMEPAD,
}


def _check_actions(config: ConfigType, value: object) -> None:
    if isinstance(value, list):
        for item in value:
            _check_actions(config, item)
    if not isinstance(value, dict):
        return
    for key, item in value.items():
        if isinstance(key, str) and key.startswith(f"{DOMAIN}.") and isinstance(item, dict):
            section = _ACTION_NEEDS.get(key.removeprefix(f"{DOMAIN}."))
            if (
                section is not None
                and item.get(CONF_ID) == config[CONF_ID]
                and section not in config
            ):
                raise cv.Invalid(f"The action '{key}' needs '{section}:' in this hid_device")
        _check_actions(config, item)


def _final_validate(config: ConfigType) -> None:
    full = fv.full_config.get()
    transport = config[CONF_TRANSPORT][CONF_TYPE]
    same = [other for other in full[DOMAIN] if other[CONF_TRANSPORT][CONF_TYPE] == transport]
    if len(same) > 1:
        raise cv.Invalid(f"Only one hid_device can use the transport '{transport}'")
    _check_security(config, full)
    _check_actions(config, dict(full))
    if transport == TRANSPORT_SOFT_USB:
        _check_soft_usb(config, full)
    elif transport == TRANSPORT_USB:
        _check_usb(full)
    else:
        _check_ble(full)


FINAL_VALIDATE_SCHEMA = _final_validate


# --- for the entity platforms ---


def _hub_config(config: ConfigType, full: ConfigType) -> ConfigType:
    return next(hub for hub in full[DOMAIN] if hub[CONF_ID] == config[CONF_HID_DEVICE_ID])


def validate_usb_hub(config: ConfigType) -> None:
    """Final validation of entities that change the USB identity."""
    if _hub_config(config, fv.full_config.get())[CONF_TRANSPORT][CONF_TYPE] == TRANSPORT_BLE:
        raise cv.Invalid("The identity can only be changed with USB, not with 'type: ble'")


async def get_usb_transport(config: ConfigType) -> cg.MockObj:
    hub = _hub_config(config, CORE.config)
    return await cg.get_variable(hub[CONF_TRANSPORT][CONF_TRANSPORT_ID])


# --- code generation ---


def _byte_array(parent: ID, name: str, data: bytes) -> tuple[cg.MockObj, int]:
    array_id = ID(f"{parent.id}_{name}", is_declaration=True, type=cg.uint8)
    return cg.static_const_array(array_id, cg.ArrayInitializer(*data)), len(data)


def _set_routes(transport: cg.MockObj, descriptors: UsbDescriptors) -> None:
    for index, interface in enumerate(descriptors.interfaces):
        for function in interface.functions:
            cg.add(
                transport.set_route(CPP_FUNCTIONS[function], index, interface.report_id(function))
            )


def _switched_functions(config: ConfigType) -> frozenset[Function]:
    """The functions that a switch of this hid_device can plug in and out."""
    return frozenset(
        function
        for conf in CORE.config.get("switch", [])
        if conf.get("platform") == DOMAIN and conf[CONF_HID_DEVICE_ID] == config[CONF_ID]
        for function in Function
        if function.value in conf
    )


def _add_variants(config: ConfigType, transport: cg.MockObj) -> list[UsbDescriptors]:
    """Descriptors for every selection the switches can make, the one with everything first."""
    parent = config[CONF_TRANSPORT][CONF_TRANSPORT_ID]
    functions = _functions(config)
    switched = [function for function in Function if function in _switched_functions(config)]
    selections = [
        functions - frozenset(removed)
        for count in range(len(switched) + 1)
        for removed in combinations(switched, count)
        if len(removed) < len(functions)
    ]
    cg.add_define("HID_DEVICE_USB_VARIANTS", len(selections))
    reports: dict[bytes, tuple[cg.MockObj, int]] = {}
    variants = [_usb_descriptors(config, selection) for selection in selections]
    for number, variant in enumerate(variants):
        cg.add(transport.add_variant())
        cg.add(transport.set_device(*_byte_array(parent, f"device_{number}", variant.device)))
        cg.add(transport.set_config(*_byte_array(parent, f"config_{number}", variant.config)))
        for index, interface in enumerate(variant.interfaces):
            if interface.xinput:
                continue
            if interface.report not in reports:
                name = f"report_{len(reports)}"
                reports[interface.report] = _byte_array(parent, name, interface.report)
            cg.add(transport.set_report(index, *reports[interface.report]))
        if variant.microsoft:
            cg.add(
                transport.set_microsoft(
                    *_byte_array(parent, f"bos_{number}", variant.bos),
                    *_byte_array(parent, f"microsoft_{number}", variant.microsoft),
                )
            )
        _set_routes(transport, variant)
    return variants


def _set_names(conf: ConfigType, transport: cg.MockObj) -> None:
    serial = conf.get(CONF_SERIAL_NUMBER, "")
    cg.add(transport.set_names(conf[CONF_MANUFACTURER], conf[CONF_NAME], serial))


async def _soft_usb_to_code(config: ConfigType, transport: cg.MockObj) -> None:
    conf = config[CONF_TRANSPORT]
    cg.add_define("USE_HID_DEVICE_SOFT_USB")
    if conf[CONF_TRACE]:
        cg.add_define("USE_HID_DEVICE_TRACE")
    cg.add(transport.set_pins(conf[CONF_DM_PIN], conf[CONF_DP_PIN], conf[CONF_PULLUP_PIN]))
    _add_variants(config, transport)
    _set_names(conf, transport)
    if CORE.is_esp8266:
        cg.add_platformio_option("board_build.f_cpu", "160000000L")
    else:
        # ESPHome and Wi-Fi stay on core 0. Core 1 runs only the USB engine, from RAM, so neither
        # flash writes nor interrupts can delay an answer to the computer.
        add_idf_sdkconfig_option("CONFIG_FREERTOS_UNICORE", True)


async def _usb_to_code(config: ConfigType, transport: cg.MockObj) -> None:
    conf = config[CONF_TRANSPORT]
    cg.add_define("USE_HID_DEVICE_NATIVE_USB")
    interfaces = _add_variants(config, transport)[0].interfaces
    hid_interfaces = [item for item in interfaces if not item.xinput]
    _set_names(conf, transport)
    if len(hid_interfaces) != len(interfaces):
        cg.add_define("USE_HID_DEVICE_XINPUT_VENDOR_CODE", XINPUT_VENDOR_CODE)
        cg.add(transport.set_pad(PadFormat.XINPUT))
    add_idf_component(name="espressif/esp_tinyusb", ref="2.2.1")
    add_idf_sdkconfig_option("CONFIG_TINYUSB_DESC_USE_ESPRESSIF_VID", False)
    add_idf_sdkconfig_option("CONFIG_TINYUSB_DESC_USE_DEFAULT_PID", False)
    add_idf_sdkconfig_option("CONFIG_TINYUSB_HID_COUNT", len(hid_interfaces))


def _ble_appearance(functions: frozenset[Function]) -> int:
    for function in (Function.KEYBOARD, Function.MOUSE, Function.GAMEPAD):
        if function in functions:
            return _APPEARANCES[function]
    return 0x03C0


async def _ble_to_code(config: ConfigType, transport: cg.MockObj) -> None:
    conf = config[CONF_TRANSPORT]
    functions = _functions(config)
    cg.add_define("USE_HID_DEVICE_BLE")
    parent = await cg.get_variable(conf[esp32_ble.CONF_BLE_ID])
    cg.add(transport.set_parent(parent))
    report_map = ble_report_map(functions, pad=_pad(config))
    cg.add(
        transport.set_report_map(*_byte_array(conf[CONF_TRANSPORT_ID], "report_map", report_map))
    )
    if Function.GAMEPAD in functions and _pad(config) is Pad.XBOX:
        # Windows loads its XInput driver for exactly this product: Xbox Series X controller.
        cg.add(transport.set_identity(0x045E, 0x0B13, 0x0509, _APPEARANCES[Function.GAMEPAD]))
        cg.add(transport.set_route(CppFunction.GAMEPAD, 0, 1))
        cg.add(transport.add_report(1, 1, XBOX_BLE_INPUT_SIZE))
        cg.add(transport.add_report(3, 2, XBOX_BLE_OUTPUT_SIZE))
    else:
        cg.add(transport.set_identity(0x303A, 0x4004, 0x0100, _ble_appearance(functions)))
        for function in REPORT_IDS:
            if function not in functions:
                continue
            report_id = REPORT_IDS[function]
            cg.add(transport.set_route(CPP_FUNCTIONS[function], 0, report_id))
            cg.add(transport.add_report(report_id, 1, REPORT_SIZES[function]))
        if Function.KEYBOARD in functions:
            cg.add(transport.add_report(REPORT_IDS[Function.KEYBOARD], 2, 1))  # LEDs
    cg.add_optional(transport.set_passkey, conf.get(CONF_PASSKEY))
    esp32_ble.register_gatts_event_handler(parent, transport)
    esp32_ble.register_gap_event_handler(parent, transport)
    esp32_ble.register_ble_status_event_handler(parent, transport)
    esp32_ble.register_bt_logger(esp32_ble.BTLoggers.GATT, esp32_ble.BTLoggers.SMP)
    cg.add_define("USE_ESP32_BLE_SERVER")
    cg.add_define("USE_ESP32_BLE_ADVERTISING")
    cg.add_define("USE_ESP32_BLE_UUID")
    add_idf_sdkconfig_option("CONFIG_BT_GATTS_ENABLE", True)


_TRANSPORT_TO_CODE = {
    TRANSPORT_SOFT_USB: _soft_usb_to_code,
    TRANSPORT_USB: _usb_to_code,
    TRANSPORT_BLE: _ble_to_code,
}


def _pad_format(config: ConfigType) -> str:
    pad = _pad(config)
    if pad is Pad.PLAYSTATION:
        return "DS4"
    if pad is Pad.GENERIC:
        return "GENERIC"
    return "XBOX_BLE" if config[CONF_TRANSPORT][CONF_TYPE] == TRANSPORT_BLE else "XINPUT"


async def to_code(config: ConfigType) -> None:
    transport = cg.new_Pvariable(config[CONF_TRANSPORT][CONF_TRANSPORT_ID])
    await _TRANSPORT_TO_CODE[config[CONF_TRANSPORT][CONF_TYPE]](config, transport)

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_transport(transport))
    cg.add(var.set_key_delay(config[CONF_KEY_DELAY]))
    cg.add(var.set_release_on_network_loss(config[CONF_RELEASE_ON_NETWORK_LOSS]))
    cg.add_optional(var.set_restart_on_network_loss, config.get(CONF_RESTART_ON_NETWORK_LOSS))
    for function in Function:
        if function in _functions(config):
            cg.add_define(f"USE_HID_DEVICE_{function.name}")
            cg.add(var.add_function(CPP_FUNCTIONS[function]))
    if CONF_KEYBOARD in config:
        cg.add(var.set_layout(config[CONF_KEYBOARD][CONF_LAYOUT]))
    if CONF_GAMEPAD in config:
        name = _pad_format(config)
        cg.add_define(f"USE_HID_DEVICE_PAD_{name}")
        cg.add(var.set_pad_format(getattr(PadFormat, name)))
    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)


# --- actions and conditions ---


_ID_SCHEMA = {cv.GenerateID(): cv.use_id(HidDevice)}


def _string_action(name: str, method: str, key: str, *, default: str | None = None) -> None:
    marker = cv.Required(key) if default is None else cv.Optional(key, default=default)
    automation.register_apply_action(
        f"{DOMAIN}.{name}",
        automation.maybe_conf(key, {**_ID_SCHEMA, marker: cv.templatable(cv.string)}),
        automation.ApplyCall(f"{method}({{}})", ((key, cg.std_string),)),
    )


automation.register_apply_action(
    f"{DOMAIN}.type",
    automation.maybe_conf(
        CONF_TEXT,
        {
            **_ID_SCHEMA,
            cv.Required(CONF_TEXT): cv.templatable(cv.string),
            cv.Optional(CONF_LAYOUT, default=""): cv.templatable(
                cv.one_of("", *LAYOUTS, lower=True)
            ),
        },
    ),
    automation.ApplyCall(
        "type_text({}, {})", ((CONF_TEXT, cg.std_string), (CONF_LAYOUT, cg.std_string))
    ),
)
_string_action("press", "press_key", CONF_KEY)
_string_action("key_down", "key_down", CONF_KEY)
_string_action("key_up", "key_up", CONF_KEY)
_string_action("click", "click_mouse", CONF_BUTTON, default="left")
_string_action("mouse_down", "mouse_down", CONF_BUTTON, default="left")
_string_action("mouse_up", "mouse_up", CONF_BUTTON, default="left")
_string_action("media", "press_media", CONF_KEY)
_string_action("gamepad_press", "press_pad", CONF_BUTTON)
_string_action("gamepad_down", "pad_down", CONF_BUTTON)
_string_action("gamepad_up", "pad_up", CONF_BUTTON)

automation.register_apply_action(
    f"{DOMAIN}.move",
    cv.Schema(
        {
            **_ID_SCHEMA,
            cv.Optional(CONF_X, default=0): cv.templatable(cv.int_),
            cv.Optional(CONF_Y, default=0): cv.templatable(cv.int_),
            cv.Optional(CONF_WHEEL, default=0): cv.templatable(cv.int_),
        }
    ),
    automation.ApplyCall(
        "move_mouse({}, {}, {})",
        ((CONF_X, cg.int_), (CONF_Y, cg.int_), (CONF_WHEEL, cg.int_)),
    ),
)
automation.register_apply_action(
    f"{DOMAIN}.gamepad_axis",
    cv.Schema(
        {
            **_ID_SCHEMA,
            cv.Required(CONF_AXIS): cv.templatable(
                cv.one_of(
                    "left_x",
                    "left_y",
                    "right_x",
                    "right_y",
                    "left_trigger",
                    "right_trigger",
                    lower=True,
                )
            ),
            cv.Required(CONF_VALUE): cv.templatable(cv.float_range(min=-100, max=100)),
        }
    ),
    automation.ApplyCall(
        "set_pad_axis({}, {})", ((CONF_AXIS, cg.std_string), (CONF_VALUE, cg.float_))
    ),
)
for _name in ("release_all", "reconnect"):
    automation.register_apply_action(
        f"{DOMAIN}.{_name}",
        automation.maybe_simple_id(_ID_SCHEMA),
        automation.ApplyCall(f"{_name}()"),
    )

_BLE_ID_SCHEMA = {cv.GenerateID(): cv.use_id(BleTransport)}
automation.register_apply_action(
    f"{DOMAIN}.allow_pairing",
    cv.Schema(
        {
            **_BLE_ID_SCHEMA,
            cv.Optional(CONF_DURATION, default="60s"): cv.positive_time_period_milliseconds,
        }
    ),
    automation.ApplyCall("allow_pairing({})", ((CONF_DURATION, cg.uint32),)),
)
automation.register_apply_action(
    f"{DOMAIN}.unpair_all",
    automation.maybe_simple_id(_BLE_ID_SCHEMA),
    automation.ApplyCall("unpair_all()"),
)
automation.register_apply_condition(
    f"{DOMAIN}.is_connected", automation.maybe_simple_id(_ID_SCHEMA), "is_connected()"
)
