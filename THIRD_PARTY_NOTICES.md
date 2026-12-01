# Third-party sources

## P4-CAN Universal

- Source: https://github.com/06066060606060/P4can-universal-unlock
- Commit: `81a42103e8dd2ee600f27ff3ecd1ac542802a029` (README version v3.35.3).
- Included unchanged: `auto_blinker_pure.h`, `das_status_pure.h`, `runtime_gate_pure.h`, `tesla_can_fields_pure.h`, `README.md`.
- The upstream README states "GNU GPL v3 or later". At the pinned commit its referenced root `LICENSE` file is absent. This repository retains that README and includes the GPLv3 text at its own root; it does not pretend an upstream LICENSE file was obtained.
- Ownership remains with the upstream authors/contributors. The adapter in `common/include/tesla_port/observer.hpp` is separate. Only read-only helpers/session observation are invoked. The other pure functions in those headers are not wired to CAN transmission.

## can2040

- Source: https://github.com/KevinOConnor/can2040
- Commit: `2988d4f11d8bff93f5a3d317fcd5e384a6aa3481`.
- Copyright (C) 2022–2026 Kevin O'Connor.
- Included unchanged: `src/can2040.c`, `src/can2040.h`, `COPYING`, README and API/Features documentation.
- License: GNU GPLv3, per source headers and included COPYING. Observe its error-handling and IRQ-latency limitations.

## External build dependencies

Pico SDK, TinyUSB, Arduino-ESP32, ESP-IDF, PlatformIO and ARM/Espressif toolchains are external dependencies, not relicensed by this repository. Their licenses remain applicable to bundled components. No official Tesla source or proprietary firmware binary is included.

`third_party/manifest.json` records SHA-256 hashes for the vendored files. `tools/check.py` verifies them without network access.
