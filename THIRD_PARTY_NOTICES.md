# 第三方来源与许可说明

## P4-CAN Universal

- 上游版本为 v3.35.3，以其 README 标注为准，对应提交 `81a42103e8dd2ee600f27ff3ecd1ac542802a029`。[上游仓库](https://github.com/06066060606060/P4can-universal-unlock)
- 原样收录的文件共 47 个，包括 40 个 `*pure.h` 头文件及其原有目录结构、`vehicle_profile.h`、`pin_config.h`、`README.md` 和 4 个上游纯 C++ 测试。完整清单和哈希见 `third_party/manifest.json`。
- 上游 README 声明采用 GNU GPL 第 3 版或更高版本。锁定的上游提交缺少 README 所引用的根目录 `LICENSE` 文件。本仓库保留上游 README，并在本仓库根目录附上 GPLv3 许可证文本。
- 版权仍归上游作者和贡献者所有。适配代码单独放在 `common/include/tesla_port/` 和 `firmware/`。RP2350 的 Core0 运行业务适配器，包含自动打灯、报文策略、设置、Continuous AP、灯光、R79、预热、换挡、Torque 和 TLSSC。C3 负责蓝牙适配器。当前预览和物理输出的范围见 [移植说明](docs/PORTING.md)。

## can2040

- 锁定提交为 `2988d4f11d8bff93f5a3d317fcd5e384a6aa3481`。[上游仓库](https://github.com/KevinOConnor/can2040)
- 版权所有 © 2022–2026 Kevin O'Connor。
- 原样收录 `src/can2040.c`、`src/can2040.h`、`COPYING`、README 以及 API 和功能文档。
- 根据源文件头和随附的 `COPYING`，许可证为 GNU GPLv3。使用时遵守其错误处理和中断延迟方面的限制。

## 外部构建依赖

Pico SDK、TinyUSB、Arduino-ESP32、ESP-IDF、PlatformIO 和 ARM/Espressif 工具链均为外部依赖。随附组件适用各自的原许可证。本仓库未收录 Tesla 官方源码或专有固件二进制文件。

`third_party/manifest.json` 记录所收录第三方文件的 SHA-256 哈希。`tools/check.py` 可离线验证这些哈希。

锁定版本中的 ESP32-P4 GPIO 单元测试存在上游默认引脚不一致的问题。默认值为 22/23，测试断言为 50/49。该测试保留为单独的按需构建目标，RP2350 的通过统计不计入此项。[移植说明](docs/PORTING.md)

## NimBLE-Arduino 2.3.6

- 锁定上游标签 `2.3.6`。[官方仓库](https://github.com/h2zero/NimBLE-Arduino)
- 外部依赖归档和 SHA-256 固定在 `tools/nimble_source.json`。PlatformIO 使用本地归档前，由 `tools/build_c3.sh` 验证。TLS 校验全部启用。
- 根目录下的许可证和声明，以及随附的 NimBLE/tinycrypt 声明，均原样保留在 `third_party/nimble-arduino/`，哈希见清单。NimBLE-Arduino 和 NimBLE 采用 Apache-2.0。其他随附组件保留各自的许可证文本，包括 tinycrypt 的 BSD 条款。

## Tesla vehicle-command v0.4.1

Mac 验证工具使用 [Tesla 官方 Go SDK](https://github.com/teslamotors/vehicle-command/tree/v0.4.1)（Apache-2.0）。模块版本和校验值见 `tools/tesla_nav/go.mod` 和 `go.sum`。SDK 源码通过 Go 模块管理，不随 C3 固件分发。C3 的独立适配代码使用 Arduino-ESP32 自带的 mbedTLS。
- 本项目的适配代码单独放在 `firmware/esp32-c3/src/s3xy_ble.cpp`，采用 GPL-3.0-or-later。真实按钮兼容性和 Wi-Fi/BLE 共存仍待硬件验证。

## P4-CAN PR #27 的服务恢复适配

上游 [PR #27](https://github.com/06066060606060/P4can-universal-unlock/pull/27)，提交 73edca193fd98e42201863d666bd5482dd33e42e，贡献者 yaj806。参考其中 service_settings.h 的四种字段变换、100 毫秒补发、2.5 秒原始报文有效期和 64 条原值记录。适配代码置于 common/include/tesla_port/service_restore.hpp、settings_policy.hpp 及本项目通信和网页层，采用 GPL-3.0-or-later。原 third_party 基线和哈希均未改变。
