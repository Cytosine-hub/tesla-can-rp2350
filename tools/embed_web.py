"""PlatformIO pre-script: embed the single offline web asset in program flash."""
from pathlib import Path
import gzip
Import("env")  # noqa: F821 - PlatformIO injects this function
root = Path(env.subst("$PROJECT_DIR")).resolve().parents[1]
payload = gzip.compress((root / "web/index.html").read_bytes(), mtime=0)
header = Path(env.subst("$BUILD_DIR")) / "generated/dashboard.hpp"
header.parent.mkdir(parents=True, exist_ok=True)
header.write_text("#pragma once\n#include <Arduino.h>\n"
                  "static const uint8_t dashboard_gz[] PROGMEM = {" +
                  ",".join(map(str, payload)) + "};\n")
env.Append(CPPPATH=[str(header.parent)])
