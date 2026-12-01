# 编译、刷写与 Mac 工具

本次本机验证工具链：Pico SDK 2.3.0，Arm GNU 14.2.rel1，picotool 2.3.0。ESP32-C3 使用 PlatformIO `espressif32@6.10.0` / Arduino-ESP32 2.0.17，4MB Flash。

## 离线测试

依赖：CMake、C++17 编译器、Python3、Node（仅用于 JS 语法检查）。

```sh
python3 tools/check.py
```

默认启用 AddressSanitizer/UndefinedBehaviorSanitizer。C++ 测试覆盖随机数据、错误/超长包恢复、CRC、状态序列化、命令范围、发送门控、过期/回绕、上游适配和跨线程有界队列；Python 测试覆盖分片、C++/Python 黄金向量和 HTTP API。

## RP2350

脚本能只读复用相邻 `../auto-kvm/.deps` 中已有的 SDK/工具链：

```sh
sh tools/build_rp2350.sh
```

也可以显式配置：

```sh
export PICO_SDK_PATH=/absolute/path/to/pico-sdk
export PICO_TOOLCHAIN_PATH=/absolute/path/to/arm-gnu-toolchain
sh tools/build_rp2350.sh
```

SDK 子模块（尤其 TinyUSB）必须已准备好。picotool 需要可被 CMake 找到；自定义安装可传 `-Dpicotool_DIR=/path/to/installed/picotool`。脚本会把参数传给 CMake。

生成 `dist/rp2350/tesla_can_rp2350.uf2`。**只刷专门用于本项目的 RP2350**，不要刷正在运行 Auto-KVM 的板。先不接收发器，按住 BOOTSEL 插入 USB，将 UF2 复制到 ROM U 盘。

RP2350 USB CDC 输出是二进制协议，不是普通串口日志。不要用串口终端的乱码来判断固件失败。协议工具会解析 CRC 和状态。

## C3

```sh
python3 -m venv .venv
.venv/bin/python -m pip install -r tools/requirements.txt
sh tools/build_c3.sh
```

生成 `dist/esp32-c3/tesla_port_c3_full.bin`（合并镜像，地址 0x0），并保留分组件文件。首次下载可通过 PlatformIO：

```sh
.venv/bin/pio run -d firmware/esp32-c3 -t upload --upload-port /dev/cu.usbmodemYOUR_C3
.venv/bin/pio device monitor -d firmware/esp32-c3 --port /dev/cu.usbmodemYOUR_C3 --baud 115200
```

如果设置了自定义 `PLATFORMIO_CORE_DIR`，以上命令也须使用同一环境变量。C3 首次需要按 BOOT 再接 USB，具体按开发板说明。

本配置目标为 ESP32-C3-Zero-M：4MB Flash，USB CDC，UART RX=20/TX=21。其他 C3 板须核对 Flash 大小和引脚；可修改 `platformio.ini` 的 `PORT_C3_UART_RX/TX`。原 P4-CAN 的 `.bin` 不适用于此组合。

USB 控制台打印 `TeslaPort-xxxxxx` 热点名、每台设备独立生成的密码及 `http://192.168.4.1`。手机连接该热点即可打开页面，无需互联网、Pi 5 或云服务。凭据保存在 C3 NVS，不保存在代码仓库。全片擦除会重新生成密码。

## Mac 直接管理 RP2350

```sh
.venv/bin/python tools/dashboard.py --serial /dev/cu.usbmodemYOUR_RP2350 --port 8080
```

浏览器打开 `http://127.0.0.1:8080`。这条路径不要求 C3 已焊好，页面与 C3 固件使用同一份 `web/index.html`。

命令行检查：

```sh
.venv/bin/python tools/portctl.py --port /dev/cu.usbmodemYOUR_RP2350 status
.venv/bin/python tools/portctl.py --port /dev/cu.usbmodemYOUR_RP2350 watch
```

其中 `/dev/cu.usbmodem...` 是 RP2350 自己的 CDC，不是 USB-CAN 的接口。

## USB-CAN 对端

到货后先确认卖家的 USB 协议，不能仅凭 Type-C/芯片型号判断。脚本支持 python-can 的 gs_usb、slcan、socketcan 后端，未宣称已购设备兼容。

```sh
brew install libusb  # 只有选择 gs_usb/pyusb 后端时才需要
.venv/bin/python tools/can_bench.py --interface gs_usb --channel 0 --bitrate 500000
```

确认是 SLCAN 设备则改用 `--interface slcan --channel /dev/cu.YOUR_ADAPTER`。厂家私有协议须取得文档后另加后端。台架上可加 `--send-test` 每 500ms 发送固定 0x710 测试帧。

软件没有自动刷设备、自动扫描车辆、或向车辆总线发送测试的步骤。
