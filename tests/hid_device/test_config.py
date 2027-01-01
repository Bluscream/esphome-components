"""Runs `esphome config` on good and bad configurations and checks what the user is told."""

from __future__ import annotations

from pathlib import Path
import subprocess
import sys

import pytest

CONFIGS = Path(__file__).parent / "configs"
COMPONENTS = CONFIGS.parent.parent.parent / "components"

ESP32 = """
esp32:
  variant: esp32
  cpu_frequency: 240MHz
  framework:
    type: esp-idf
"""
S3 = """
esp32:
  variant: esp32s3
  framework:
    type: esp-idf
logger:
  hardware_uart: UART0
"""
C3 = "esp32:\n  variant: esp32c3\n  framework:\n    type: esp-idf\n"
ESP8266 = "esp8266:\n  board: d1_mini\n"


def device(transport: str, *functions: str, extra: str = "") -> str:
    lines = ["hid_device:", "  id: pc", "  transport:", f"    type: {transport}"]
    return "\n".join([*lines, *(f"  {function}" for function in functions), extra, ""])


def validate(config: Path) -> tuple[int, str]:
    command = [sys.executable, "-m", "esphome", "config", str(config)]
    result = subprocess.run(command, capture_output=True, text=True, check=False)
    return result.returncode, " ".join((result.stdout + result.stderr).split())


@pytest.mark.parametrize("name", sorted(path.stem for path in CONFIGS.glob("*.yaml")))
def test_examples_are_valid(name: str) -> None:
    if name == "common":
        pytest.skip("only included by the others")
    code, output = validate(CONFIGS / f"{name}.yaml")
    assert code == 0, output


BAD = {
    "nothing_selected": (S3 + device("usb"), "Select at least one"),
    "usb_on_classic": (ESP32 + device("usb", "keyboard:"), "type: soft_usb"),
    "soft_usb_on_s3": (S3 + device("soft_usb", "keyboard:"), "use 'type: usb'"),
    "bluetooth_on_esp8266": (ESP8266 + device("ble", "keyboard:"), "no Bluetooth"),
    "bluetooth_without_stack": (C3 + device("ble", "keyboard:"), "esp32_ble"),
    "xbox_on_soft_usb": (
        ESP32 + device("soft_usb", "gamepad: {type: xbox}"),
        "needs full-speed USB",
    ),
    "too_much_for_soft_usb": (
        ESP32 + device("soft_usb", "keyboard:", "mouse:", "media_keys:"),
        "bios: false",
    ),
    "playstation_over_bluetooth": (
        C3 + "esp32_ble:\n" + device("ble", "gamepad: {type: playstation}"),
        "classic Bluetooth",
    ),
    "xbox_and_keyboard_over_bluetooth": (
        C3 + "esp32_ble:\n" + device("ble", "keyboard:", "gamepad: {type: xbox}"),
        "only as a device of its own",
    ),
    "slow_clock": (
        ESP32.replace("240", "160") + device("soft_usb", "keyboard:"),
        "cpu_frequency: 240MHz",
    ),
    "same_pin_twice": (
        ESP32 + device("soft_usb", "keyboard:").replace("soft_usb", "soft_usb\n    dm_pin: 22"),
        "three different pins",
    ),
    "boot_pin": (
        ESP32 + device("soft_usb", "keyboard:").replace("soft_usb", "soft_usb\n    dm_pin: 12"),
        "dm_pin",
    ),
    "bluetooth_next_to_soft_usb": (
        ESP32 + "esp32_ble:\n" + device("soft_usb", "keyboard:"),
        "second processor core",
    ),
    "interrupt_on_esp8266": (
        ESP8266
        + "binary_sensor:\n  - platform: gpio\n    pin: D6\n    id: door\n"
        + device("soft_usb", "keyboard:"),
        "use_interrupt: false",
    ),
    "open_api": (
        S3 + "wifi:\n  ssid: a\n  password: abcdefgh\napi:\n" + device("usb", "keyboard:"),
        "has to be encrypted",
    ),
    "logger_on_the_same_port": (
        S3.replace("UART0", "USB_CDC") + device("usb", "keyboard:"),
        "hardware_uart: UART0",
    ),
    "default_logger_on_the_same_port": (
        S3.replace("  hardware_uart: UART0\n", "") + device("usb", "keyboard:"),
        "hardware_uart: UART0",
    ),
    "pulse_counter_on_esp8266": (
        ESP8266
        + "sensor:\n  - platform: pulse_counter\n    pin: D6\n    id: pulses\n"
        + device("soft_usb", "keyboard:"),
        "measure or receive pulses",
    ),
    "pin_on_the_wrong_chip": (
        S3 + device("soft_usb", "keyboard:").replace("soft_usb", "soft_usb\n    dm_pin: 21"),
        "use 'type: usb'",
    ),
    "action_without_function": (
        S3
        + device(
            "usb", "keyboard:", extra="  on_connect:\n    - hid_device.click:\n        id: pc"
        ),
        "needs 'mouse:'",
    ),
    "switch_without_function": (
        S3
        + device("usb", "keyboard:")
        + "switch:\n  - platform: hid_device\n    mouse:\n      name: Mouse\n",
        "needs 'mouse:'",
    ),
    "switch_over_bluetooth": (
        C3
        + "esp32_ble:\n"
        + device("ble", "keyboard:")
        + "switch:\n  - platform: hid_device\n    keyboard:\n      name: Keyboard\n",
        "These switches need USB",
    ),
    "vendor_id_too_long": (
        S3 + device("usb", "keyboard:").replace("type: usb", "type: usb\n    vendor_id: 0x12345"),
        "vendor_id",
    ),
    "name_with_umlaut": (
        S3 + device("usb", "keyboard:").replace("type: usb", "type: usb\n    name: K\u00f6nig"),
        "plain ASCII",
    ),
    "identity_over_bluetooth": (
        C3
        + "esp32_ble:\n"
        + device("ble", "keyboard:")
        + "text:\n  - platform: hid_device\n    vendor_id:\n      name: Vendor\n",
        "only be changed with USB",
    ),
    "reset_button_without_fields": (
        S3
        + device("usb", "keyboard:")
        + "button:\n  - platform: hid_device\n    reset_identity:\n      name: Reset\n",
        "needs identity fields",
    ),
    "unknown_key_in_combo": (
        S3
        + device("usb", "keyboard:")
        + "button:\n  - platform: hid_device\n    key_combos: [ctrl+bogus]\n",
        "'bogus' is not the name of a key",
    ),
    "two_keys_in_combo": (
        S3
        + device("usb", "keyboard:")
        + "button:\n  - platform: hid_device\n    key_combos: [ctrl+a+b]\n",
        "more than one key",
    ),
    "unknown_bios_key": (
        S3
        + device("usb", "keyboard:")
        + "switch:\n  - platform: hid_device\n    enter_bios: {name: BIOS, keys: [f13]}\n",
        "'f13' is not the name of a key",
    ),
    "bios_without_keyboard": (
        S3
        + device("usb", "mouse:")
        + "switch:\n  - platform: hid_device\n    enter_bios: {name: BIOS}\n",
        "'enter_bios' needs 'keyboard:'",
    ),
    "media_buttons_without_media_keys": (
        S3
        + device("usb", "keyboard:")
        + "button:\n  - platform: hid_device\n    media_keys:\n",
        "need 'media_keys:'",
    ),
    "enter_boot_menu_without_keyboard": (
        S3
        + device("usb", "mouse:")
        + "switch:\n  - platform: hid_device\n    enter_boot_menu: {name: Boot}\n",
        "'enter_boot_menu' needs 'keyboard:'",
    ),
    "restart_too_soon": (
        S3 + device("usb", "keyboard:", extra="  restart_on_network_loss: 5s"),
        "restart_on_network_loss",
    ),
    "combo_without_keyboard": (
        S3
        + device("usb", "mouse:")
        + "button:\n  - platform: hid_device\n    key_combos:\n",
        "need 'keyboard:'",
    ),
    "crash_button_without_keyboard": (
        S3
        + device("usb", "mouse:")
        + "button:\n  - platform: hid_device\n    crash_windows: {name: Crash}\n",
        "need 'keyboard:'",
    ),
    "two_devices_on_one_port": (
        S3 + "hid_device:\n" + 2 * "  - transport: {type: usb}\n    keyboard:\n",
        "Only one hid_device",
    ),
}


def test_crash_button_is_disabled_by_default() -> None:
    code, output = validate(CONFIGS / "soft-esp32-km.yaml")
    assert code == 0, output
    crash = output.split("crash_windows: ")[1].split("switch:")[0]
    assert "disabled_by_default: true" in crash and "entity_category: config" in crash, crash


@pytest.mark.parametrize("name", BAD)
def test_mistakes_are_explained(name: str, tmp_path: Path) -> None:
    body, message = BAD[name]
    header = f"esphome:\n  name: bad\nexternal_components:\n  - source: {COMPONENTS}\n"
    config = tmp_path / "bad.yaml"
    config.write_text(header + body, encoding="utf-8")
    code, output = validate(config)
    assert code != 0, output
    assert message in output, output
