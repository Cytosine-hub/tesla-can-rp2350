"""Read the shared release number. Each wire component fits in one byte."""
from pathlib import Path
import re

VERSION = (Path(__file__).resolve().parents[1] / "VERSION").read_text().strip()
if not re.fullmatch(r"(?:0|[1-9][0-9]{0,2})(?:\.(?:0|[1-9][0-9]{0,2})){2}", VERSION) or any(
    int(part) > 255 for part in VERSION.split(".")
):
    raise ValueError("Expected VERSION in major.minor.patch format with components 0..255")
