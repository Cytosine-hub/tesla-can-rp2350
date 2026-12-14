# 首轮验证记录 · 2026-12-01

本文保留首轮离线验证时的状态。后续硬件进展见 [BRINGUP.md](BRINGUP.md)，两板通信恢复及短时稳定性结果见 [2026-12-04 验收记录](VALIDATION_20261204.md)。

工程路径：`~/Projects/tesla-can-rp2350`。版本 0.1.0，独立台架开发版。

## 已通过

- `python3 tools/check.py`：上游文件哈希核对通过；C++ CTest 通过，内部包含 11 组检查（含 100 万随机输入字节、5000 次协议往返、30 万项跨线程队列传递）；Python 10 项协议/API 检查通过；网页 JS 语法检查通过。
- 原生 C++ 检查启用 AddressSanitizer 和 UndefinedBehaviorSanitizer。
- `sh tools/build_rp2350.sh`：Pico SDK 2.3.0 / Arm GNU 14.2.rel1 / picotool 2.3.0，RP2350 Arm Secure 固件编译、链接、UF2 生成通过。两个核各使用 4 KiB 栈。
- `sh tools/build_c3.sh`：PlatformIO espressif32 6.10.0 / Arduino-ESP32 2.0.17，ESP32-C3 4MB 固件编译及包含 bootloader、partition、boot_app0、app 的合并镜像生成通过。
- 管理页：本机模拟器实际浏览器检查，速率修改收到回执、接收帧采样显示、无实体跳线时发送按钮禁用；桌面及 390×844 手机视口检查通过，浏览器控制台无脚本错误。
- 固件产物位于 `dist/rp2350/` 和 `dist/esp32-c3/`，文件摘要记录于 `dist/manifest.json`。

## 未验证

- 没有刷写任何设备，未连接车辆或 CAN 总线。
- RP2350 实际板型/修订、GPIO、波形、三路负载、丢帧、错误恢复、跳线拔除和供电行为未实测。
- C3 的 Wi-Fi/UART/NVS 及网页在真实板上的运行未实测。
- 已购 USB-CAN 的固件协议、Mac 软件支持和接地关系未识别。
- 未进行任何 EAP 主动执行功能的实车验证；当前也没有接入这些主动功能。

## 下次入口

配件到货后按 `docs/BRINGUP.md` 依次检查：独立刷写 → UART → CAN0 两节点台架 → CAN1/CAN2 → 负载/故障。完整功能移植状态见 `docs/PORTING.md`。
