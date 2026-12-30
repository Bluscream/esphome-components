"""Checks the descriptors of every possible combination of functions."""

from __future__ import annotations

from collections import defaultdict
import hashlib
from itertools import combinations, product

import descriptors as d
import pytest

ALL_FUNCTIONS = [
    frozenset(chosen)
    for count in range(1, len(d.Function) + 1)
    for chosen in combinations(d.Function, count)
]
INPUT, OUTPUT, FEATURE = 0x80, 0x90, 0xB0


def report_bits(report: bytes) -> dict[tuple[int, int], int]:
    """Bits per (kind, report id) of a report descriptor; fails if it is malformed."""
    bits: dict[tuple[int, int], int] = defaultdict(int)
    size = count = report_id = depth = at = 0
    while at < len(report):
        length = (0, 1, 2, 4)[report[at] & 3]
        tag = report[at] & 0xFC
        value = int.from_bytes(report[at + 1 : at + 1 + length], "little")
        at += 1 + length
        assert at <= len(report)
        if tag == 0x74:
            size = value
        elif tag == 0x94:
            count = value
        elif tag == 0x84:
            report_id = value
        elif tag in (INPUT, OUTPUT, FEATURE):
            assert depth > 0
            bits[tag, report_id] += size * count
        elif tag == 0xA0:
            depth += 1
        elif tag == 0xC0:
            depth -= 1
            assert depth >= 0
    assert depth == 0
    return bits


def walk(config: bytes) -> list[bytes]:
    parts = []
    at = 0
    while at < len(config):
        assert config[at] >= 2
        parts.append(config[at : at + config[at]])
        at += config[at]
    assert at == len(config)
    return parts


@pytest.mark.parametrize("with_id", [False, True])
@pytest.mark.parametrize("function", list(d.Function))
def test_generic_reports_have_the_promised_size(function: d.Function, with_id: bool) -> None:
    bits = report_bits(d.collection(function, with_id=with_id))
    report_id = d.REPORT_IDS[function] if with_id else 0
    assert bits[INPUT, report_id] == 8 * d.REPORT_SIZES[function]
    assert {kind for kind, _ in bits} <= {INPUT, OUTPUT}
    if with_id:
        assert d.REPORT_SIZES[function] + 1 <= 8 or function is d.Function.KEYBOARD


@pytest.mark.parametrize("functions", ALL_FUNCTIONS, ids=lambda f: "+".join(sorted(f)))
@pytest.mark.parametrize(
    ("pad", "boot_mouse", "low_speed"), list(product(d.Pad, [True, False], [True, False]))
)
def test_every_usb_combination(
    functions: frozenset[d.Function], pad: d.Pad, boot_mouse: bool, low_speed: bool
) -> None:
    interfaces = d.interfaces_for(functions, pad=pad, boot_mouse=boot_mouse)
    assert sorted(f for item in interfaces for f in item.functions) == sorted(functions)
    identity = d.UsbIdentity(0x1234, 0x5678)
    special_pad = d.Function.GAMEPAD in functions and pad is not d.Pad.GENERIC
    if low_speed and (len(interfaces) > 2 or special_pad):
        with pytest.raises(d.DescriptorError):
            d.usb_descriptors(interfaces, identity, low_speed=True)
        return
    result = d.usb_descriptors(interfaces, identity, low_speed=low_speed)
    assert len(result.device) == 18
    parts = walk(result.config)
    assert int.from_bytes(parts[0][2:4], "little") == len(result.config)
    assert parts[0][4] == len(interfaces)
    numbers = [part[2] for part in parts if part[1] == 4]
    assert numbers == list(range(len(interfaces)))
    endpoints = [part[2] for part in parts if part[1] == 5]
    assert len(set(endpoints)) == len(endpoints)
    # An ESP32-S3 has four IN endpoints besides endpoint 0, software USB two.
    assert sum(1 for address in endpoints if address & 0x80) <= (2 if low_speed else 4)
    hid_lengths = [
        int.from_bytes(part[7:9], "little") for part in parts if part[1] == 0x21 and len(part) == 9
    ]
    assert hid_lengths == [len(item.report) for item in interfaces if not item.xinput]


def test_boot_interfaces_have_no_report_ids() -> None:
    interfaces = d.interfaces_for(frozenset(d.Function), pad=d.Pad.GENERIC, boot_mouse=True)
    assert [item.protocol for item in interfaces] == [1, 2, 0]
    for item in interfaces[:2]:
        assert all(report_id == 0 for _, report_id in report_bits(item.report))
        assert item.report_id(item.functions[0]) == 0


def test_dualshock_reports() -> None:
    (interface,) = d.interfaces_for(
        frozenset({d.Function.GAMEPAD}), pad=d.Pad.PLAYSTATION, boot_mouse=True
    )
    # Sizes from Linux' hid-playstation, which count the report id.
    assert report_bits(interface.report) == {
        (INPUT, 1): 8 * (64 - 1),
        (OUTPUT, 5): 8 * (32 - 1),
        (FEATURE, 0x02): 8 * (37 - 1),
        (FEATURE, 0x12): 8 * (16 - 1),
        (FEATURE, 0xA3): 8 * (49 - 1),
    }
    assert interface.report_id(d.Function.GAMEPAD) == 1


def test_xbox_bluetooth_report_is_the_original() -> None:
    digest = "a681e2cb8b5d9466f258e2f07f0fcc518ec438231af1b61b125c213d2c62e165"
    assert hashlib.sha256(d.XBOX_BLE_REPORT).hexdigest() == digest
    assert report_bits(d.XBOX_BLE_REPORT) == {
        (INPUT, 1): 8 * d.XBOX_BLE_INPUT_SIZE,
        (OUTPUT, 3): 8 * d.XBOX_BLE_OUTPUT_SIZE,
    }


def test_microsoft_descriptors_only_next_to_other_functions() -> None:
    identity = d.UsbIdentity(0x045E, 0x028E)
    alone = d.interfaces_for(frozenset({d.Function.GAMEPAD}), pad=d.Pad.XBOX, boot_mouse=True)
    assert not d.usb_descriptors(alone, identity, low_speed=False).bos
    together = d.interfaces_for(frozenset(d.Function), pad=d.Pad.XBOX, boot_mouse=True)
    result = d.usb_descriptors(together, identity, low_speed=False)
    assert int.from_bytes(result.device[2:4], "little") == 0x0210
    assert int.from_bytes(result.microsoft[8:10], "little") == len(result.microsoft)
    assert result.microsoft[22] == 3  # the interface it speaks of
    assert int.from_bytes(result.bos[2:4], "little") == len(result.bos) == 33
    assert int.from_bytes(result.bos[29:31], "little") == len(result.microsoft)


def test_release_number_follows_the_functions() -> None:
    identity = d.UsbIdentity(1, 2)
    releases = set()
    for functions in ALL_FUNCTIONS:
        interfaces = d.interfaces_for(functions, pad=d.Pad.GENERIC, boot_mouse=True)
        releases.add(d.usb_descriptors(interfaces, identity, low_speed=False).device[12:14])
    assert len(releases) == len(ALL_FUNCTIONS)


def test_bluetooth_map() -> None:
    everything = d.ble_report_map(frozenset(d.Function), pad=d.Pad.GENERIC)
    assert len(everything) <= 512
    assert {report_id for kind, report_id in report_bits(everything) if kind == INPUT} == set(
        d.REPORT_IDS.values()
    )
    for pad in (d.Pad.XBOX, d.Pad.PLAYSTATION):
        with pytest.raises(d.DescriptorError):
            d.ble_report_map(frozenset(d.Function), pad=pad)


def test_string_descriptor() -> None:
    assert d.string_descriptor("Hi") == b"\x06\x03H\0i\0"
    with pytest.raises(d.DescriptorError):
        d.string_descriptor("x" * 31)
