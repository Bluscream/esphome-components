"""The key names that the configuration check accepts are the ones the firmware knows."""

from __future__ import annotations

import ast
from pathlib import Path
import re

COMPONENT = Path(__file__).parent.parent.parent / "components" / "hid_device"


def names_in_firmware(table: str) -> set[str]:
    source = (COMPONENT / "keymap.cpp").read_text(encoding="utf-8")
    body = source.split(f"constexpr NamedKey {table}[] = {{")[1].split("};")[0]
    return set(re.findall(r'\{"(\w+)",', body))


def words_in_check(name: str) -> set[str]:
    tree = ast.parse((COMPONENT / "keys.py").read_text(encoding="utf-8"))
    value = next(
        node.value
        for node in tree.body
        if isinstance(node, ast.Assign) and getattr(node.targets[0], "id", "") == name
    )
    texts = [n.value for n in ast.walk(value) if isinstance(n, ast.Constant)]
    return {word for text in texts for word in text.split()}


def test_same_keys() -> None:
    assert words_in_check("KEYS") == names_in_firmware("KEYS")
    assert words_in_check("MODIFIERS") == names_in_firmware("MODIFIERS")


def test_same_media_keys() -> None:
    source = (COMPONENT / "input_engine.cpp").read_text(encoding="utf-8")
    body = source.split("parse_media_key(std::string_view name) {")[1].split("};")[0]
    assert words_in_check("MEDIA_KEYS") == set(re.findall(r'\{"(\w+)",', body))
