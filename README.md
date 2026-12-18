# Tesla 3CAN 仪表

RP2350 负责三路 CAN 通信和本地信号处理，ESP32-C3 提供 Wi-Fi 管理页面和蓝牙导航摘要。两块板通过 UART 交换状态和配置。项目独立开发，与 Tesla 无隶属关系。

[下载最新固件](https://github.com/Cytosine-hub/tesla-can-rp2350/releases/latest) · [第三方来源与许可](THIRD_PARTY_NOTICES.md) · [GPLv3](LICENSE)

## v0.4.4 更新

本版两块板均为 v0.4.4，新增一个 `.tpbundle` 文件更新双板。新版页面确认提示后自动停止 CAN、车辆功能和研究记录，先更新 C3 并等待试运行确认，再更新 RP2350。主控需要已安装 A/B 版。

**旧版 C3 页面首次升级需要先安装一次 C3 单板包。** 先在旧页面停止研究记录、停机并等待确认，选择 ESP32-C3 并上传 `tesla_port_c3-v0.4.4.tpfw`。重启、试运行完成后重新加载页面，再选择「双板统一升级」和 `tesla-can-v0.4.4.tpbundle`，点「开始更新」。流程将跳过已确认安装的同一构建，继续更新主控。以后使用统一包时无需单独点停机。详细步骤与首次 USB 安装方法见 [v0.4.4 Release](https://github.com/Cytosine-hub/tesla-can-rp2350/releases/tag/v0.4.4)。

服务恢复修正了打开补发后压低即时回发频率的问题。即时回发继续按原车输入判断，额外补发独立限速为每 100 毫秒一次，默认关闭。尚未在实车验证该修正是否解决全部失效现象。

iPhone 使用 Safari「共享 → 添加到主屏幕」，开启「作为网页 App 打开」（如有），从桌面图标启动后可隐藏浏览器地址栏和工具栏。普通 Safari 标签页提供「全屏指南」，系统状态栏和手势条由 iOS 控制。

本版通过离线与 WebKit/Chrome 模拟验证，尚未完成手机真机、实车及真实双板统一 OTA 验证。更新期间保持网页在前台，不刷新或关闭。中断后重新连接并选择同一统一包，可跳过已确认安装的板。两块板分别升级与回滚，可能暂时处于不同版本。

## 功能

- 手机横屏显示车速、挡位、驾驶模式及三路总线状态。前台每 0.5 秒读取精简车况，后台暂停轮询。
- 蓝牙配对申请车辆监测权限。导航时显示剩余距离、剩余时间和预计到达电量，多个浏览器共用连接。
- 已保存的开关和网络配置可跨重启保留。有人直连 C3 时暂停外部 Wi-Fi 自动重连，最后一台设备离开 60 秒后恢复。
- 支持双板状态监测、连接诊断和网页固件升级。RP2350 需要安装 A/B 版才能通过网页升级。

## 使用前

**本项目用于台架研究。空白配置下静默测试默认关闭，CAN 可实际收发，业务开关默认关闭。** 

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

PlatformIO 在编译时将 `web/` 下的页面和字段定义嵌入固件。构建目录中的 `firmware.bin` 为应用镜像。首次 USB 安装可使用 Releases 里的 `full.bin`，单板网页升级使用匹配板型的 `.tpfw`，双板升级使用新版页面的 `.tpbundle`。

### 生成升级文件

完成 C3 与 RP2350 A/B 构建后，运行以下必要的打包步骤。输出两块板的 TPFW、一个 TPFB 统一包和 SHA-256 校验文件。

```sh
python3 firmware/package_release.py --rp-build build/ab --output release
```

TPFB 容器保留两段完整 TPFW 以及构建时间，浏览器分段上传，各板继续独立校验和试运行。首次 USB 安装所需的 C3 `full.bin` 与 RP 分区安装 UF2 可直接下载 Release 附件。
