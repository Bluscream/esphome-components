"""Loads descriptors.py without the package around it, which would import ESPHome."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys

SOURCE = Path(__file__).parent.parent.parent / "components" / "hid_device" / "descriptors.py"

spec = importlib.util.spec_from_file_location("descriptors", SOURCE)
assert spec is not None and spec.loader is not None
module = importlib.util.module_from_spec(spec)
sys.modules["descriptors"] = module
spec.loader.exec_module(module)
