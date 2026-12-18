# SPDX-License-Identifier: GPL-3.0-or-later
"""PlatformIO build step for the embedded dashboard."""
import gzip
import hashlib
import json
import os
from pathlib import Path
import time

Import("env")
project = Path(env.subst("$PROJECT_DIR")).resolve()
root = project.parents[1]
archive = root / ".deps" / "NimBLE-Arduino-2.3.6.tar.gz"
if hashlib.sha256(archive.read_bytes()).hexdigest() != "a587d8f28e07a86f3d36465091b94fd4e3375d0045f0ed496538175a11a46b19":
    raise ValueError("NimBLE-Arduino archive checksum mismatch")

# Keep host-specific paths out of diagnostic strings in the firmware.
framework = env.PioPlatform().get_package_dir("framework-arduinoespressif32")
env.Append(CCFLAGS=[f"-ffile-prefix-map={framework}=arduino",
                    f"-ffile-prefix-map={root}=project"])

assets = {"dashboard": (root / "web/index.html").read_bytes()}
for name in ("business_schema", "advanced_schema"):
    value = json.loads((root / "web" / (name + ".json")).read_text(encoding="utf-8"))
    assets[name] = json.dumps(value, ensure_ascii=False, separators=(",", ":")).encode("utf-8")

header = Path(env.subst("$BUILD_DIR")) / "generated/dashboard.hpp"
header.parent.mkdir(parents=True, exist_ok=True)
version = (project / "VERSION").read_text().strip()
with header.open("w", encoding="utf-8") as output:
    output.write("#pragma once\n#include <Arduino.h>\n")
    output.write(f"static constexpr uint32_t port_c3_build_epoch = {int(os.environ.get('SOURCE_DATE_EPOCH', time.time()))}u;\n")
    output.write(f'static constexpr char port_c3_version[] = "{version}";\n')
    for name, data in assets.items():
        blob = gzip.compress(data, mtime=0)
        output.write(f"static const uint8_t {name}_gz[] PROGMEM = {{")
        output.write(",".join(map(str, blob)) + "};\n")
env.Append(CPPPATH=[str(header.parent)])
