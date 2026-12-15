# 编译、刷写与 Mac 工具

本次本机验证工具链：Pico SDK 2.3.0，Arm GNU 14.2.rel1，picotool 2.3.0。ESP32-C3 使用 PlatformIO `espressif32@6.10.0` / Arduino-ESP32 2.0.17，4MB Flash。

## 离线测试

依赖：CMake、C++17 编译器、Python3、Node（仅用于 JS 语法检查）。

```sh
python3 tools/check.py
```

默认启用 AddressSanitizer/UndefinedBehaviorSanitizer。C++ 测试覆盖随机数据、错误/超长包恢复、CRC、状态序列化、命令范围、发送门控、过期/回绕、上游适配和跨线程有界队列；Python 测试覆盖分片、C++/Python 黄金向量和 HTTP API。

### 自动打灯 CSV 回放

网页导出的六列 CSV 可送入原生适配器：

```sh
python3 tools/feature_replay.py /absolute/path/can-sample.csv --vehicle highland --turn stalkless
python3 tools/feature_replay.py /absolute/path/can-sample.csv --vehicle highland --turn stalkless --preview-auto-blinker
```

第一条默认关闭，所有 would_signal=0；第二条才预览决定，仍不打开设备、不发送 CAN。可选 `--buses 0 1 2`、`--delay-ms 2000`、`--stabilize-seconds 10`。输出 JSONL 含 would_signal（0/1左/2右）、token、AP 新鲜度、NOA 阶段和 armed。时间倒退会重置会话，u32 正常回绕保留。

Highland 必须显式选择 stalk/stalkless；YL 默认逻辑映射2/0/1，其他默认0/1/2。这些是上游候选映射，不表示本车验证。网页采样非全量记录，缺帧回放无决定不能反推功能或硬件故障。统一业务回放也调用相同的 C++ BusinessRuntime：

```sh
python3 tools/business_replay.py /absolute/path/can-sample.csv
python3 tools/business_replay.py /absolute/path/can-sample.csv --settings /absolute/path/settings.json --output /absolute/path/preview.jsonl
```

未提供参数文件时全部关闭。settings.json是 `GET /api/business` 中的完整settings对象，57字段必须齐全；用预览页配置后可从该只读API保存。输出为每份输入后的快照，包括各功能累计数、最后提案与输入状态。不会打开串口；没有连续空闲tick或全量提案日志，CSV缺失的中间状态无法补回。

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

脚本会校验官方 NimBLE-Arduino 2.3.6 归档的SHA-256，首次下载至`.deps/`；来源、提交和摘要在`tools/nimble_source.json`，不依赖手改本机库。普通PlatformIO直接构建前应先运行一次该脚本以准备归档。BLE无线和按钮动作授权均默认关闭，注册表可保留，尚未真实配对验收。

生成 `dist/esp32-c3/tesla_port_c3_full.bin`（合并镜像，地址 0x0），并保留分组件文件。首次下载可通过 PlatformIO：

```sh
.venv/bin/pio run -d firmware/esp32-c3 -t upload --upload-port /dev/cu.usbmodemYOUR_C3
.venv/bin/pio device monitor -d firmware/esp32-c3 --port /dev/cu.usbmodemYOUR_C3 --baud 115200
```

如果设置了自定义 `PLATFORMIO_CORE_DIR`，以上命令也须使用同一环境变量。C3 首次需要按 BOOT 再接 USB，具体按开发板说明。

本配置目标为 ESP32-C3-Zero-M：4MB Flash，USB CDC，UART RX=20/TX=21。其他 C3 板须核对 Flash 大小和引脚；可修改 `platformio.ini` 的 `PORT_C3_UART_RX/TX`。原 P4-CAN 的 `.bin` 不适用于此组合。

全新设备、首次从无引导版本升级或恢复出厂后，连接 `TCAN`，初始密码为 `admin123456`。打开 `http://192.168.4.1` 修改热点密码，再重连并配置 Wi-Fi。用户设置保存在 C3 NVS，密码只在本机 USB 控制台打印。外部 Wi-Fi 连通后关闭 C3 热点，改用 `http://zzb.local` 或当前 IP 访问。断开后自动恢复 C3 热点。开启自动连接时，只有外部网络未连接且热点无人直连满 60 秒才重试已保存的网络。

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

### 无车台架验收

两块板上电且 UART 已接好时，用 Mac 打开 RP2350 的串口即可验收。X179 保持脱离车辆。

```sh
.venv/bin/python tools/portctl.py --port /dev/cu.usbmodemYOUR_RP2350 verify
```

`verify` 通过 USB 连续读取四份诊断，检查每个采样间隔都有 C3 有效包、链路错误没有新增、CAN 模式始终为静默或关闭且 TX 计数未增长。`firmware_readers` 标明已装主控能否返回业务预览、扩展预览、研究记录状态、遥测和维护快照。链路判定与这些查询的支持情况各自显示。命令只读取诊断和状态。台架验收通过后，车辆解码、物理 CAN 负载和业务响应仍需各自验证。

排查手机 `rp2350_timeout` 时，诊断版 RP2350 可通过 USB 读取只读计数：

```sh
.venv/bin/python tools/portctl.py --port /dev/cu.usbmodemYOUR_RP2350 diagnostics
```

先读取基线，在手机点击一次采样开关后再次读取。UART 接收字节不增加时检查 C3 TX→RP2350 GP9 的输出、接触和路由；字节增加但硬件 FE/PE/BE/OE 标志增长时检查电平、时钟、信号质量和接收溢出；只有分包/CRC 错误时继续核对接收内容和协议边界。这些计数用于缩小范围，不能单独认定硬件损坏。普通 0.1.0 固件没有该命令，须先刷含该功能的 RP2350 UF2；本轮排查不要求重刷现有 C3。只读诊断也不要求 GP22 跳线或 Bench 模式。

## USB-CAN 对端

到货后先确认卖家的 USB 协议，不能仅凭 Type-C/芯片型号判断。脚本支持 python-can 的 gs_usb、slcan、socketcan 后端，未宣称已购设备兼容。

```sh
brew install libusb  # 只有选择 gs_usb/pyusb 后端时才需要
.venv/bin/python tools/can_bench.py --interface gs_usb --channel 0 --bitrate 500000
```

确认是 SLCAN 设备则改用 `--interface slcan --channel /dev/cu.YOUR_ADAPTER`。厂家私有协议须取得文档后另加后端。台架上可加 `--send-test` 每 500ms 发送固定 0x710 测试帧。

软件没有自动刷设备、自动扫描车辆、或向车辆总线发送测试的步骤。

## 完整软件版本额外构建

```sh
sh tools/build_rp2350_ota.sh
```

此命令用独立build-rp2350-ota目录，不覆盖普通RP构建；生成可选A/B固件、分区installer和TPFW。两板包都由tools/firmware_package.py校验项目/板型/长度/SHA256。首次安装/OTA步骤和限制见OTA.md与FLASHING.md。固定上游122路由映射纳入tools/check.py；新协议原生黄金向量与假USB/HTTP测试也在其中。
