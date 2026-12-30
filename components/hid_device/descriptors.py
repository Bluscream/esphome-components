"""USB and Bluetooth descriptors for exactly the functions a configuration selects.

Pure Python without ESPHome imports, so the unit tests can check every combination.
"""

from __future__ import annotations

from dataclasses import dataclass
from enum import IntEnum, StrEnum
import zlib


class Function(StrEnum):
    KEYBOARD = "keyboard"
    MOUSE = "mouse"
    MEDIA = "media_keys"
    GAMEPAD = "gamepad"


class Pad(StrEnum):
    GENERIC = "generic"
    XBOX = "xbox"
    PLAYSTATION = "playstation"


class Protocol(IntEnum):
    """HID boot protocol of an interface: what a BIOS understands without reading descriptors."""

    NONE = 0
    KEYBOARD = 1
    MOUSE = 2


class DescriptorError(ValueError):
    """The selected functions do not fit into one device."""


# Report ids where functions share an interface (USB) or the one report map (Bluetooth).
REPORT_IDS = {
    Function.KEYBOARD: 1,
    Function.MEDIA: 2,
    Function.GAMEPAD: 3,
    Function.MOUSE: 4,
}

# Payload without the report id. Software USB carries at most 8 bytes including the id.
REPORT_SIZES = {
    Function.KEYBOARD: 8,
    Function.MEDIA: 2,
    Function.GAMEPAD: 7,
    Function.MOUSE: 4,
}

_KEYBOARD_BODY = bytes.fromhex(
    "050719e029e71500250175019508810295017508810395057501050819012905"
    "910295017503910395067508150026ff000507190029ff8100"
)
_MOUSE_BODY = bytes.fromhex(
    "0901a1000509190129051500250195057501810295017503810305010930093109381581257f750895038106c0"
)
_MEDIA_BODY = bytes.fromhex("150026ff0319002aff03751095018100")
# X, Y, Z, Rz (0..255), hat (0..7, 8 = centred), 13 buttons, 7 bits padding.
_GAMEPAD_BODY = bytes.fromhex(
    "0930093109320935150026ff007508950481020939150025073500463b01651475"
    "04950181426500450005091901290d150025017501950d810295078103"
)

# Application collections: usage page and usage of each function.
_COLLECTIONS = {
    Function.KEYBOARD: (bytes.fromhex("05010906a101"), _KEYBOARD_BODY),
    Function.MOUSE: (bytes.fromhex("05010902a101"), _MOUSE_BODY),
    Function.MEDIA: (bytes.fromhex("050c0901a101"), _MEDIA_BODY),
    Function.GAMEPAD: (bytes.fromhex("05010905a101"), _GAMEPAD_BODY),
}

# DualShock 4: input 1 (64 bytes with id), output 5, and the feature reports that the Linux driver
# hid-playstation and Steam ask for (calibration 0x02, pairing 0x12, firmware 0xA3).
_DS4_REPORT = bytes.fromhex(
    "05010905a10185010930093109320935150026ff007508950481020939150025"
    "073500463b016514750495018142650005091901290e150025017501950e8102"
    "0600ff0920750695011500257f810205010933093415"
    "0026ff007508950281020600ff092195368102"
    "85050922951f9102"
    "850209249524b102"
    "85120902950fb102"
    "85a3090195"
    "30b102c0"
)

# Xbox Series X controller over Bluetooth, input 1 (16 bytes) and rumble output 3 (8 bytes).
# From Mystfit/ESP32-BLE-CompositeHID (MIT), which read it from a real controller.
XBOX_BLE_REPORT = bytes.fromhex(
    "05010905a101850109 01a1000930093115002 7ffff0000950275108102c00901a100"
    "09320935150027ffff0000950275108102c0050209c5150026ff039501750a8102"
    "150025007506950181030502 09c4150026ff039501750a81021500250075069501"
    "81030501093915012508350 0463b01661400750495018142750495011500250035"
    "004500650081030509190 1290f1500250175019 50f810215002500750195018103"
    "050c0ab2001500250195017501810215002500750795018103050f09218503a102"
    "099715002501750495019102150025007504950191030970150025647508950491"
    "0209506601 10550e150026ff0075089501910209a7150026ff00750895019102"
    "65005500097c150026ff00750895019102c0c0".replace(" ", "")
)
XBOX_BLE_INPUT_SIZE = 16
XBOX_BLE_OUTPUT_SIZE = 8

XINPUT_REPORT_SIZE = 20
XINPUT_VENDOR_CODE = 0x20  # bRequest with which Windows fetches the Microsoft descriptor


@dataclass(frozen=True, slots=True)
class Interface:
    """One USB interface."""

    functions: tuple[Function, ...]
    report: bytes
    protocol: Protocol = Protocol.NONE
    xinput: bool = False
    out_endpoint: bool = False
    shared: bool = False  # its reports start with an id from REPORT_IDS

    def report_id(self, function: Function) -> int:
        """The id sent in front of a function's reports, 0 for none."""
        if self.shared:
            return REPORT_IDS[function]
        return 1 if self.report is _DS4_REPORT else 0


@dataclass(frozen=True, slots=True)
class UsbIdentity:
    vendor: int
    product: int
    device_class: int = 0
    usb_version: int = 0x0110
    release: int | None = None


@dataclass(frozen=True, slots=True)
class UsbDescriptors:
    interfaces: tuple[Interface, ...]
    device: bytes
    config: bytes
    microsoft: bytes = b""  # Microsoft OS 2.0 set, only for XInput next to other functions
    bos: bytes = b""


def collection(function: Function, *, with_id: bool) -> bytes:
    """The report descriptor of one generic function."""
    head, body = _COLLECTIONS[function]
    report_id = bytes((0x85, REPORT_IDS[function])) if with_id else b""
    return head + report_id + body + b"\xc0"


def interfaces_for(
    functions: frozenset[Function], *, pad: Pad, boot_mouse: bool
) -> tuple[Interface, ...]:
    """Distribute functions over interfaces.

    Keyboard and mouse get interfaces of their own without report ids: some firmware ignores the
    boot protocol switch and reads the report as it comes. Everything else shares one.
    """
    result: list[Interface] = []
    shared: list[Function] = []
    if Function.KEYBOARD in functions:
        report = collection(Function.KEYBOARD, with_id=False)
        result.append(Interface((Function.KEYBOARD,), report, Protocol.KEYBOARD))
    if Function.MOUSE in functions:
        if boot_mouse:
            report = collection(Function.MOUSE, with_id=False)
            result.append(Interface((Function.MOUSE,), report, Protocol.MOUSE))
        else:
            shared.append(Function.MOUSE)
    if Function.MEDIA in functions:
        shared.append(Function.MEDIA)
    if Function.GAMEPAD in functions and pad is Pad.GENERIC:
        shared.append(Function.GAMEPAD)
    if shared:
        report = b"".join(collection(function, with_id=True) for function in shared)
        result.append(Interface(tuple(shared), report, shared=True))
    if Function.GAMEPAD in functions and pad is Pad.PLAYSTATION:
        result.append(Interface((Function.GAMEPAD,), _DS4_REPORT, out_endpoint=True))
    if Function.GAMEPAD in functions and pad is Pad.XBOX:
        result.append(Interface((Function.GAMEPAD,), b"", xinput=True, out_endpoint=True))
    return tuple(result)


def _word(value: int) -> bytes:
    return value.to_bytes(2, "little")


def _endpoint(address: int, size: int, interval: int) -> bytes:
    return bytes((7, 5, address, 3)) + _word(size) + bytes((interval,))


def _interface_block(index: int, interface: Interface, *, low_speed: bool) -> bytes:
    number = index + 1
    endpoints = 2 if interface.out_endpoint else 1
    if interface.xinput:
        # Like a wired Xbox 360 controller; the vendor descriptor repeats the endpoint addresses.
        head = bytes((9, 4, index, 0, endpoints, 0xFF, 0x5D, 0x01, 0))
        head += bytes((0x11, 0x21, 0x00, 0x01, 0x01, 0x25, 0x80 | number, XINPUT_REPORT_SIZE))
        head += bytes((0x00, 0x00, 0x00, 0x00, 0x13, number, 0x08, 0x00, 0x00))
        return head + _endpoint(0x80 | number, 32, 4) + _endpoint(number, 32, 8)
    subclass = 1 if interface.protocol else 0
    block = bytes((9, 4, index, 0, endpoints, 3, subclass, interface.protocol, 0))
    block += bytes((9, 0x21, 0x11, 0x01, 0, 1, 0x22)) + _word(len(interface.report))
    if low_speed:
        return block + _endpoint(0x80 | number, 8, 10)
    block += _endpoint(0x80 | number, 64, 4 if interface.protocol is Protocol.KEYBOARD else 1)
    if interface.out_endpoint:
        block += _endpoint(number, 64, 4)
    return block


def _microsoft_set(xinput_interface: int) -> bytes:
    """Microsoft OS 2.0 descriptors: bind Windows' XInput driver to one interface of several."""
    compatible = _word(20) + _word(3) + b"XUSB10".ljust(16, b"\0")
    function = _word(8) + _word(2) + bytes((xinput_interface, 0)) + _word(8 + len(compatible))
    function += compatible
    configuration = _word(8) + _word(1) + bytes((0, 0)) + _word(8 + len(function)) + function
    return (
        _word(10)
        + _word(0)
        + bytes.fromhex("00000306")
        + _word(10 + len(configuration))
        + configuration
    )


def _bos(microsoft: bytes) -> bytes:
    uuid = bytes.fromhex("df60ddd88945c74c9cd2659d9e648a9f")
    capability = bytes((28, 0x10, 5, 0)) + uuid + bytes.fromhex("00000306")
    capability += _word(len(microsoft)) + bytes((XINPUT_VENDOR_CODE, 0))
    return bytes((5, 0x0F)) + _word(5 + len(capability)) + bytes((1,)) + capability


def usb_descriptors(
    interfaces: tuple[Interface, ...], identity: UsbIdentity, *, low_speed: bool
) -> UsbDescriptors:
    """Device and configuration descriptor for the given interfaces."""
    if low_speed:
        if len(interfaces) > 2:
            raise DescriptorError("software USB has room for two interfaces")
        if any(interface.xinput or interface.out_endpoint for interface in interfaces):
            raise DescriptorError("this gamepad type needs full-speed USB")
    elif len(interfaces) > 4:
        raise DescriptorError("the USB hardware has room for four interfaces")
    blocks = b"".join(
        _interface_block(index, interface, low_speed=low_speed)
        for index, interface in enumerate(interfaces)
    )
    # Bus powered, 100 mA. Remote wake-up only where the hardware can signal it.
    config = bytes((9, 2)) + _word(9 + len(blocks)) + bytes((len(interfaces), 1, 0))
    config += bytes((0x80 if low_speed else 0xA0, 50)) + blocks
    xinput = [index for index, interface in enumerate(interfaces) if interface.xinput]
    microsoft = _microsoft_set(xinput[0]) if xinput and len(interfaces) > 1 else b""
    release = identity.release
    if release is None:
        # Windows remembers descriptors by vendor, product and release number.
        reports = b"".join(interface.report for interface in interfaces)
        release = 0x1000 | (zlib.crc32(config + reports) & 0x0FFF)
    usb_version = 0x0210 if microsoft else identity.usb_version
    device = bytes((18, 1)) + _word(usb_version) + bytes((identity.device_class,) * 3)
    device += bytes((8 if low_speed else 64,)) + _word(identity.vendor) + _word(identity.product)
    device += _word(release) + bytes((1, 2, 0 if low_speed else 3, 1))
    return UsbDescriptors(
        interfaces, device, config, microsoft, _bos(microsoft) if microsoft else b""
    )


def string_descriptor(text: str) -> bytes:
    """A USB string descriptor."""
    data = text.encode("utf-16-le")
    if len(data) > 60:
        raise DescriptorError("USB names can have at most 30 characters")
    return bytes((2 + len(data), 3)) + data


def ble_report_map(functions: frozenset[Function], *, pad: Pad) -> bytes:
    """The report map of a Bluetooth LE device."""
    if Function.GAMEPAD in functions and pad is Pad.XBOX:
        if len(functions) > 1:
            raise DescriptorError(
                "Windows accepts the Xbox gamepad over Bluetooth only as a device of its own; "
                "remove the other functions or use 'type: generic'"
            )
        return XBOX_BLE_REPORT
    if Function.GAMEPAD in functions and pad is Pad.PLAYSTATION:
        raise DescriptorError(
            "a PlayStation-style gamepad needs classic Bluetooth, which this component does not "
            "offer; use native USB on an ESP32-S2 or S3"
        )
    return b"".join(
        collection(function, with_id=True) for function in REPORT_IDS if function in functions
    )
