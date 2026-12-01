# Tesla CAN · RP2350 + ESP32-C3

将 P4-CAN Universal 的部分平台无关逻辑移植到现有 RP2350 / Pico 2 兼容板，并使用独立 ESP32-C3 提供手机 Wi-Fi 管理。主控不更换为 ESP32-P4。

**当前为 0.1.0 台架开发版，尚未经过硬件测试，也不是完整 EAP 固件。** 三路 CAN、通信和管理页面已有代码；车辆报文修改、自动打灯等主动功能尚未接入。页面不会把未实现的功能显示成可用开关。

## 当前已实现

- RP2350：can2040 三路 PIO CAN，默认 500 kbit/s 真静默模式（不发送、不 ACK）。core1 处理 CAN，core0 处理 USB/UART 和观察逻辑，各路有独立的有界接收队列。
- C3：2.4 GHz Wi-Fi AP、每台设备生成并保存的密码、离线中文管理页、实时主控状态、模式/速率配置、帧采样与 CSV 下载。
- 两板通信：921600 / 8N1，COBS + CRC32，分包/粘包恢复、包长限制、命令回执、断线显示。
- Mac：可跳过 C3，直接经 RP2350 USB CDC 使用同一管理页面。
- 台架：实体 GP22→GND 跳线 + 显式 Bench 模式才允许 ACK 和固定测试帧（0x700/0x701/0x702，每路最多 10 次请求/秒）。命令成功表示已排队；TX 计数才表示 can2040 报告发送成功。
- 上游解码：手动选择总线配置后，观察 DAS/AP、hands-on、车速、NOA 会话影子状态；状态有时效，不会产生车辆控制报文。
- 离线：协议/边界/队列/上游适配测试、本机页面模拟器和 API 测试。

## 硬件

| 部件 | 数量 | 说明 |
|---|---:|---|
| 已有 RP2350 / Pico 2 兼容板 | 1 | 独立运行本固件，不与 Auto-KVM 混刷 |
| ESP32-C3 开发板 | 1 | 首个目标是微雪 ESP32-C3-Zero-M；其他 C3 板须核对实际引脚 |
| SN65HVD230 模块 | 3 | 每路一个；3.3V 供电；确认终端电阻能断开 |
| 已购 USB-CAN | 1 | Mac 调试协议待识别，未假定其支持 gs_usb |
| USB 数据线、杜邦线、短双绞线 | 按需 | 两板首次各自 USB 供电，UART 只接 TX/RX/GND |

具体接线见 [docs/WIRING.md](docs/WIRING.md)。**CAN-H/L 只接收发器，不能接主控 GPIO；不要把车辆低压电源直接接到开发板。**

## 无配件也能运行的页面

```sh
cd ~/Projects/tesla-can-rp2350
python3 tools/dashboard.py --simulate --port 8080
```

Mac 浏览器打开 `http://127.0.0.1:8080`。黄色提示条明确标注模拟数据。需要测试按钮状态时，启动参数加 `--bench-jumper`，仅在模拟器中模拟实体跳线。

## 构建和检查

```sh
python3 -m venv .venv
.venv/bin/python -m pip install -r tools/requirements.txt
python3 tools/check.py
```

`tools/check.py` 不连接硬件；它启动一个临时的本机回环 HTTP 测试服务。

RP2350 需要 Pico SDK >=2.0（本次验证用 2.3.0）、TinyUSB 子模块、CMake、ARM GCC 和 picotool 2.3。构建脚本优先复用相邻 `auto-kvm/.deps`，只读使用该项目的工具链，不修改其代码。

```sh
sh tools/build_rp2350.sh
sh tools/build_c3.sh
```

若不复用相邻项目，设置 `PICO_SDK_PATH`，需要时再设置 `PICO_TOOLCHAIN_PATH`。详见 [docs/BUILD.md](docs/BUILD.md)。输出位于 `dist/`，上电前阅读 [docs/BRINGUP.md](docs/BRINGUP.md)。

## 到货后的开发入口

1. 先验证 RP2350 USB 和 C3 AP，然后验证两板 UART 状态链路。
2. 单独台架上接一块收发器和 USB-CAN，验证 CAN0，随后分别验证 CAN1、CAN2。
3. 验证跳线拔除、断线、不同速率、负载和丢帧，再考虑三路并发。
4. 补充车型、年款、HW/车机版本及真实抓包后，再按 [docs/PORTING.md](docs/PORTING.md) 逐项移植功能。

can2040 不具备完整的硬件 CAN 故障状态转换，三路资源可用不等于三路稳定性已验证。静默接收在两节点台架上不会提供 ACK，如何建立测试总线见 bring-up 文档。

## 目录

```text
common/include/tesla_port/  两块板和原生测试共用的协议、数据模型、观察逻辑
firmware/rp2350/           Pico SDK 三路 CAN 主控固件
firmware/esp32-c3/         PlatformIO Wi-Fi / 网页固件
web/index.html            固件与模拟器共用的离线管理页面
tools/                    构建、Mac USB 管理、CAN 对端和模拟器
tests/                    原生 C++ 和 Python/API 测试
third_party/              固定提交的上游源码与 SHA-256 清单
docs/                     接线、编译、台架验收和功能移植进度
```

## 来源和许可

GPLv3；保留上游声明及副本。P4-CAN 基线为 `81a42103e8dd2ee600f27ff3ecd1ac542802a029`，can2040 为 `2988d4f11d8bff93f5a3d317fcd5e384a6aa3481`。具体路径、摘要和许可证情况见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) 及 [third_party/manifest.json](third_party/manifest.json)。

这是独立研究工程，与 Tesla 无关联。当前固件仅用于独立台架验证。
