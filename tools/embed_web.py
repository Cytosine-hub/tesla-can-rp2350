"""PlatformIO pre-script: keep the dashboard and its immutable schemas in flash."""
import gzip
import json
from pathlib import Path
import sys
import time

Import("env")  # noqa: F821 - PlatformIO injects this function
root = Path(env.subst("$PROJECT_DIR")).resolve().parents[1]
sys.path.insert(0, str(root / "tools"))
try:
    import advanced_fields
    import business
    from firmware_version import VERSION
finally:
    sys.path.pop(0)

# Reuse the generated wire offsets and the USB dashboard's capability mask.
# Compress at build time, like the page. The browser does the decompression,
# so the C3 never needs a second buffer for a decoded schema.
assets = {"dashboard_gz": gzip.compress((root / "web/index.html").read_bytes(), mtime=0)}
for name, schema in (("business_schema", business.schema()), ("advanced_schema", advanced_fields.SCHEMA)):
    data = json.dumps(schema, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    assets[name + "_gz"] = gzip.compress(data, mtime=0)

header = Path(env.subst("$BUILD_DIR")) / "generated/dashboard.hpp"
header.parent.mkdir(parents=True, exist_ok=True)
with header.open("w", encoding="utf-8") as stream:
    stream.write("#pragma once\n#include <Arduino.h>\n")
    stream.write(f"static constexpr uint32_t port_c3_build_epoch = {int(time.time())}u;\n")
    stream.write(f'static constexpr char port_c3_version[] = "{VERSION}";\n')
    for name, data in assets.items():
        stream.write(f"static const uint8_t {name}[] PROGMEM = {{")
        stream.write(",".join(map(str, data)) + "};\n")
env.Append(CPPPATH=[str(header.parent)])
