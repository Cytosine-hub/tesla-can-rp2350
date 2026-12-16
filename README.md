# Tesla 3CAN 仪表

RP2350 负责三路 CAN 通信和本地信号处理，ESP32-C3 提供 Wi-Fi 管理页面和蓝牙导航摘要。两块板通过 UART 交换状态和配置。项目独立开发，与 Tesla 无隶属关系。

[下载最新固件](https://github.com/Cytosine-hub/tesla-can-rp2350/releases/latest) · [第三方来源与许可](THIRD_PARTY_NOTICES.md) · [GPLv3](LICENSE)

## 功能

- 手机横屏显示车速、挡位、驾驶模式及三路总线状态。前台每 0.5 秒读取精简车况，后台暂停轮询。
- 蓝牙配对申请车辆监测权限。导航时显示剩余距离、剩余时间和预计到达电量，多个浏览器共用连接。
- 已保存的开关和网络配置可跨重启保留。有人直连 C3 时暂停外部 Wi-Fi 自动重连，最后一台设备离开 60 秒后恢复。
- 支持双板状态监测、连接诊断和网页固件升级。RP2350 需要安装 A/B 版才能通过网页升级。

## 使用前

**本项目用于台架研究。空白配置下静默测试默认关闭，CAN 可实际收发，业务开关默认关闭。** 已配置的设备会恢复保存的设置。刷写、首次配置和验证期间请断开车辆，保持稳定供电。仅监听时先启用静默测试并核对状态。当前发布包已完成离线验证，未完成本版实车和长期稳定性验证。

首次安装和后续升级使用不同文件，文件名和顺序见 [Releases](https://github.com/Cytosine-hub/tesla-can-rp2350/releases/latest)。首次连接管理热点 `TCAN`，使用公开初始密码 `admin123456`，访问 `http://192.168.4.1/` 后立即按引导修改密码。仅接入可信网络。连接外部 Wi-Fi 后可从同一局域网访问 `http://zzb.local/`，域名无法解析时使用设备页显示的 IP 地址。

## 从源码构建

各板版本分别记录在 [RP2350 VERSION](firmware/rp2350/VERSION) 和 [C3 VERSION](firmware/esp32-c3/VERSION)。以下命令从仓库根目录执行。

### RP2350

目标板为 4 MB Pico 2。准备 CMake、Arm GNU 14.2.rel1、Pico SDK 2.3.0（含 TinyUSB 子模块）及 picotool 2.3.0，配置 `PICO_SDK_PATH`，必要时同时设置 `PICO_TOOLCHAIN_PATH`。

```sh
cmake -S firmware/rp2350 -B build/standard -DCMAKE_BUILD_TYPE=Release
cmake --build build/standard --parallel
cmake -S firmware/rp2350 -B build/ab -DPORT_ENABLE_OTA=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/ab --parallel
picotool partition create firmware/rp2350/partitions.json build/ab/partition_installer.uf2
```

两个目录分别输出同名的 `tesla_can_rp2350.uf2`。普通版可直接使用 USB 安装，A/B 版首次安装需要先刷分区文件。安装分区会覆盖原应用布局。

### ESP32-C3

目标板为 ESP32-C3-Zero-M，4 MB Flash。使用 PlatformIO Core 6.2.0 和 `espressif32@6.10.0`。下载固定版本的 NimBLE-Arduino 并核对摘要，再构建应用。

```sh
mkdir -p .deps
curl -fL https://codeload.github.com/h2zero/NimBLE-Arduino/tar.gz/refs/tags/2.3.6 -o .deps/NimBLE-Arduino-2.3.6.tar.gz
echo "a587d8f28e07a86f3d36465091b94fd4e3375d0045f0ed496538175a11a46b19  .deps/NimBLE-Arduino-2.3.6.tar.gz" | shasum -a 256 -c - && pio run -d firmware/esp32-c3
```

PlatformIO 在编译时将 `web/` 下的页面和字段定义嵌入固件。构建目录中的 `firmware.bin` 为应用镜像。首次 USB 安装可使用 Releases 里的 `full.bin`，网页升级只接受匹配板型的 `.tpfw`。
