# 第三方来源与许可

项目沿用 [GNU GPL 第 3 版](LICENSE)。上游版权归各自作者所有。2026 年 12 月的 RP2350 与 ESP32-C3 移植代码位于 `common/` 和 `firmware/`。收录的第三方文件保持原样，各组件的上游地址、固定提交与文件 SHA-256 见[来源清单](third_party/manifest.json)。

- [P4-CAN Universal v3.35.3](https://github.com/06066060606060/P4can-universal-unlock/tree/81a42103e8dd2ee600f27ff3ecd1ac542802a029) 的可移植头文件按[原始 README](third_party/p4can/README.md) 中的 GPLv3 或更高版本声明使用。该提交未包含其 README 所指的根目录 LICENSE，本项目随附 GPLv3 全文。
- [can2040](https://github.com/KevinOConnor/can2040/tree/2988d4f11d8bff93f5a3d317fcd5e384a6aa3481) © 2022–2026 Kevin O'Connor，见 [GPLv3](third_party/can2040/COPYING)。
- [NimBLE-Arduino 2.3.6](https://github.com/h2zero/NimBLE-Arduino/tree/2.3.6) 作为外部依赖。保留 [Apache-2.0 许可与声明](third_party/nimble-arduino/)、[NimBLE 声明](third_party/nimble-arduino/src/nimble/NOTICE) 和 [tinycrypt 许可](third_party/nimble-arduino/src/nimble/ext/tinycrypt/LICENSE)。
- RP2350 的外部依赖含 [Pico SDK](third_party/pico-sdk/LICENSE.TXT) 和 [TinyUSB](third_party/tinyusb/LICENSE)。
- ESP32-C3 的外部依赖包括 [Arduino-ESP32 2.0.17](https://github.com/espressif/arduino-esp32/tree/2.0.17) 与 [ESP-IDF 4.4.7](https://github.com/espressif/esp-idf/tree/v4.4.7)，各组件保留各自许可。

服务恢复四种模式与可选周期补发参考 [P4-CAN PR #27](https://github.com/06066060606060/P4can-universal-unlock/pull/27)，固定提交 `73edca193fd98e42201863d666bd5482dd33e42e`。项目适配位于 `common/include/tesla_port/service_restore.hpp` 和 `settings_policy.hpp`，第三方原文件未改写。
