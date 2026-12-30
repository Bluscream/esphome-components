"""The complete example in the README is valid and leaves no key of the component out."""

from __future__ import annotations

from pathlib import Path
import re

from test_config import COMPONENTS, validate

README = COMPONENTS / "hid_device" / "README.md"
SURROUNDINGS = f"""
esphome:
  name: readme
external_components:
  - source: {COMPONENTS}
esp32:
  variant: esp32s3
  framework:
    type: esp-idf
logger:
  hardware_uart: UART0
esp32_ble:
  id: ble
"""


def example() -> str:
    readme = README.read_text(encoding="utf-8")
    return readme.split("<!-- complete-example -->")[1].split("```yaml")[1].split("```")[0]


def test_complete_example_is_valid(tmp_path: Path) -> None:
    config = tmp_path / "readme.yaml"
    config.write_text(SURROUNDINGS + example(), encoding="utf-8")
    code, output = validate(config)
    assert code == 0, output


def test_complete_example_has_every_key() -> None:
    sources = "".join(
        path.read_text(encoding="utf-8") for path in (COMPONENTS / "hid_device").glob("*.py")
    )
    keys = set(re.findall(r'^CONF_\w+ = "(\w+)"', sources, re.MULTILINE))
    keys |= set(re.findall(r'^    (?:KEYBOARD|MOUSE|MEDIA|GAMEPAD) = "(\w+)"', sources, re.MULTILINE))
    assert {"keyboard", "vendor_id", "passkey"} <= keys
    missing = {key for key in keys if not re.search(rf"\b{key}: ?", example())}
    assert not missing


def test_complete_example_has_every_action() -> None:
    source = (COMPONENTS / "hid_device" / "__init__.py").read_text(encoding="utf-8")
    actions = set(re.findall(r'_string_action\("(\w+)"', source))
    actions |= set(re.findall(r'f"\{DOMAIN\}\.([a-z]\w*)"', source))
    actions |= {"release_all", "reconnect"}
    assert len(actions) > 15
    missing = {action for action in actions if f"hid_device.{action}:" not in example()}
    assert not missing


def test_every_option_is_explained() -> None:
    head = example().split("switch:")[0]
    lines = [line for line in head.splitlines() if re.match(r"\s+(- |# )?\w+:", line)]
    unexplained = [
        line for line in lines if "  # " not in line.lstrip(" #") and "logger.log" not in line
    ]
    # The second device repeats keys that the first one explains.
    assert unexplained == ["  - id: wireless", "    transport:", "    keyboard:"]
