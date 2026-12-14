# 配件到货后的台架验收

当前记录：**截至 2026-12-05，RP2350 USB、C3 基本管理链路，以及 CAN0↔CAN1、CAN0↔CAN2 分轮基本收发通过；其余按下列分项继续验收。** 编译通过、少量帧通过均不等于三路并发、负载及长期稳定性通过。

## 2026-12-03 实测记录

- 主控：照片显示为 Pico 2 / RP2350；芯片修订和 Flash 容量尚未读取确认。使用本项目 0.1.0 台架固件，未回读校验固件哈希。当日最初测试时 C3 尚未烧录，后续 C3 进展见下节。
- RP2350 USB：可持续读取合法 CRC 状态、接收命令回执和帧采样。实体 GP22→GND 状态已识别。重插 USB 后当前 `SerialBackend` 不自动重连，需重启 dashboard 服务；离线页面保留旧计数且禁用操作。
- 对照台架：CAN0 GP2/TX、GP3/RX；CAN1 GP4/TX、GP5/RX。两块 SN65HVD230 共用 RP2350 3V3/GND；3V3 用绝缘 Y 形线分供，3V3_EN 不作供电。两块模块 H→H、L→L，各启用一个 120Ω 终端；XCAN 的 H/L 脱离该对照台架。
- 两路均显式切为 Bench，速率 500 kbit/s；CAN2 保持 Silent。各仅请求一次固件内置固定测试帧，结果如下。

| 方向 | 对端采样 ID | 对端采样数据 | 发送端 TX 增量 | 接收端 RX 增量 | 两路错误/丢弃 |
|---|---|---|---|---|---|
| CAN0 → CAN1 | 0x700 | `54 43 52 00 00 00 00 00` | 1 | 1 | 均为 0 |
| CAN1 → CAN0 | 0x701 | `54 43 52 01 00 00 00 00` | 1 | 1 | 均为 0 |

- 测试后两路恢复 Silent，最终各为 RX=1、TX=1、errors=0、dropped=0；采样关闭。GP22 跳线仍在，尚未进行拔跳线自动回退验证。没有由此验证真静默无 ACK、CAN2、其他速率、三路负载、长期稳定性或车辆功能。
- XCAN 对照：Mac 枚举名称 XCAN-USB、VID:PID=0c72:000c；MacCAN PCBUSB 0.13 与本地构建 PeakUSB（`cliffrubio/macos-can-drivers` 提交 `d2d06333ce988916c971c25d4707afb25fde76ae`）均可打开通道，但固定帧双向测试未通过，RP2350 发送尝试时 parse_error 增长。读取的适配器配置为 500k、非监听模式。更换一块收发器后仍失败；尚不能区分适配器、其线缆/端子和协议兼容问题。仅 USB 枚举或 API 发送成功不能视为 CAN 发送成功。
- 在先前 XCAN 台架上，用户测得模块供电约 3.2V、断电 H-L 约 60Ω，模块 TX/RX 与 GP2/GP3 的空闲电平各约 3.2V；这些静态读数不替代动态信号验证。
- Linux 对照：XCAN 改接树莓派，内核 `6.18.34+rpt-rpi-2712` 的原生 `peak_usb` 驱动枚举出 `can0`。用户确认此轮仅 CAN0↔XCAN 两节点、XCAN 的 120Ω 已打开。通过 SSH 配置正常模式（非 listen-only）、500 kbit/s、sample-point 0.875、restart-ms 0；RP2350 CAN0 为 Bench，CAN1/CAN2 为 Silent。Pi 的 CAN RAW socket 关闭本地 loopback，只提交一帧固定 `0x710 / 54 45 53 54 00 00 00 00`，主控未收到；主控再请求一次内置 0x700，Pi 未收到、主控 TX 成功计数无增量且 parse_error 增长。Linux 的 socket 写入成功及接口 TX packets=1 不作为物理 CAN 成功的证据。测试后 RP2350 恢复 Silent、采样关闭，Pi can0 置 DOWN。
- Linux 有效测试前的一次脚本尝试因先绑定 DOWN 接口而收到 ENETDOWN 并提前退出，未提交 Pi 测试帧；该轮不用于判断 XCAN。启动顺序修正并确认 Pi 固定帧提交后才进行了上述有效复测。Mac 与 Linux 均未通过，使故障范围进一步集中于 XCAN、其线缆/端子或设备协议实现，但尚未证明具体硬件损坏。
- 本机原始日志：`can0-can1-bringup-20261203.log`（双路通过）、`can0-bringup-20261203.log` 与 `can0-peakusb-20261203.log`（Mac/XCAN 未通过）、`can0-pi-linux-20261203.log`（Linux/XCAN，含首次无效尝试及后续有效复测），按 `.gitignore` 留在本机。日志反映基本台架测试，未作为完整验收。

## 2026-12-05 CAN0↔CAN2 实测记录

- CAN2 接线初期，RP2350 USB 反复出现/消失，读取时报 `Device not configured`，未取得有效状态，未切入 Bench、未发送测试帧。更换 USB 线/口后仍观察到不稳定；此轮不计作 CAN 收发失败。
- 用户断电隔离 CAN2 后，RP2350 连续 8 秒状态正常；随后依次只接回模块 3.3V/GND、再接 TX→GP6/RX→GP7（H/L 仍断开），两轮各 15 秒状态正常、运行时间单调增加。用户最后将 CAN0 与 CAN2 的 H→H、L→L 接回，正式测试前又观察 5 秒正常。重新接线后问题未复现，尚未确定先前掉线的具体原因，不能直接归因于某根线或模块损坏。
- 正式测试于北京时间 00:21 进行：RP2350 USB CDC、GP22→GND 已确认，两路显式切为 Bench、500 kbit/s，CAN1 始终 Silent。用户确认 CAN0 TX/RX 为 GP2/GP3、CAN2 TX/RX 为 GP6/GP7，独立台架 H/L 已接好。每个方向仅请求一次固件固定测试帧，命令回执、发送成功计数及对端帧采样共同核对如下。

| 方向 | 对端采样 ID | 对端采样数据 | 发送端 TX 增量 | 接收端 RX 增量 | 两路错误/丢弃增量 |
|---|---|---|---|---|---|
| CAN0 → CAN2 | 0x700 | `54 43 52 00 00 00 00 00` | 1 | 1 | 均为 0 |
| CAN2 → CAN0 | 0x702 | `54 43 52 02 00 00 00 00` | 1 | 1 | 均为 0 |

- 完成后两路恢复 Silent，采样恢复 false；CAN0/CAN2 各为 RX=1、TX=1、errors=0、dropped=0，CAN1 RX/TX/errors/dropped 全为 0。GP22 跳线仍在；历史 link_errors=180 未增长，stream_dropped=0。未重新烧录任何设备。
- 原始本机日志 `can0-can2-bringup-20261205.log` 包含初期 USB 不稳定、分步隔离观察与最后成功双向测试；按 `.gitignore` 留在本机。仅验证 500 kbit/s 双向各一帧，未验证三路并发、负载、其他速率、拔跳线自动回退、长期运行或车辆功能。

### 2026-12-05 GP22 跳线门控实测

- 后续于北京时间 00:25，在相同 CAN0↔CAN2 独立台架上验证运行中拔跳线。测试前确认 GP22→GND 在位，三路 Silent、采样 false，再仅将 CAN0/CAN2 设为 Bench，CAN1 保持 Silent。没有请求发送任何测试帧。
- 用户保持通电拔除 GP22 端，下一份观察到 jumper=false 的状态中，CAN0/CAN2 已均回到 Silent，epoch 从 4 增至 5；主控运行时间持续增长。未在两者之间发送恢复 Silent 命令，因此确认了运行中的自动模式回退。
- 跳线仍拔除时，分别请求 CAN0/CAN2 进入 Bench，均被拒绝，回执为 JumperRequired（code=2）；三路继续 Silent。
- 用户保持通电重新接回 GP22→GND，主控显示 jumper=true，但三路仍为 Silent，继续观察 2 秒未自动进入 Bench。结束时再次显式确认两路 Silent、采样仍 false；CAN0/CAN2 的 RX/TX 仍各为 1/1，CAN1 为 0/0，错误及丢弃均为 0，历史 link_errors=180 未增长。
- 此轮通过的是两路模式回退、无跳线时 Bench 请求拒绝及重插不自动恢复 Bench。由于未排队发送任何帧，尚未实测待发帧清空；也未测 CAN1 从 Bench 回退、物理 ACK/TXD 波形或确定的回退延迟。USB 状态约每 500ms 推送，不能据此宣称亚毫秒级回退。原始本机日志 `jumper-check-20261205.log` 按 `.gitignore` 保留。

### 2026-12-05 C3 页面 UART 断线与恢复

- 两板保持 USB 供电，三路 Silent、采样 false。用户只拔掉 RP2350 GP8→C3 GPIO20/RX 这根线，UART 另一方向及共地保持连接，C3 热点继续可用。
- 用户确认手机页面自动显示“主控离线”，采样、模式和速率控件变灰。代码的主控状态失效阈值为 1500ms，页面每 1000ms 轮询；本次未精确测量实际页面切换时间，不将配置阈值当成实测延迟。
- 用户保持通电接回同一根线，确认页面自动恢复“主控在线”、控件恢复可操作。同期 RP2350 USB 观察 10 秒，运行时间从 530500ms 增至 540500ms，无掉线或重启迹象；三路始终 Silent，CAN0/CAN2 TX 仍各为 1，CAN1 为 0，采样保持 false，link_errors=180 未增长、stream_dropped=0。
- 本轮确认的是单向 UART 接收线断开与恢复时的页面联机状态、控件可用性和主控模式保持。没有进行 C3 断电重启、Wi-Fi 重新关联、RP2350 复位或新 boot_id 切换测试；也没有构造离线 HTTP 请求检验后端拒绝。本机证据 `uart-reconnect-20261205.log` 按 `.gitignore` 留存。

### 2026-12-05 C3 单独断电重启与热点恢复

- 测试前保存 RP2350 基线：uptime=661500ms、三路 Silent、capture=false，CAN0/CAN2 TX 各为 1、CAN1 为 0，link_errors=180、stream_dropped=0。用户按步骤先隔离 C3 端 GPIO20/RX、GPIO21/TX 两根线再断 C3 USB，RP2350 保持供电；随后恢复 C3 USB、热点和 UART。
- 用户确认 C3 重启后可以用原密码重新连接热点，页面重新显示主控在线。未在聊天或日志保存密码。
- 恢复后读取 RP2350 状态及 UART 诊断，并继续观察 8 秒：uptime=997500ms，相比基线增加 336000ms，与主机实际经过约 336059ms 一致，未见主控重启迹象。三路均 Silent、采样仍关闭，发送/错误/丢弃计数未增加；link_errors=180、stream_dropped=0。UART malformed=180、framing=350、breaks=350，CRC/parity/overflow/overrun 均为 0，USB 分包/CRC/overflow 均为 0。
- 通过范围为本次按先隔离 UART 的步骤进行 C3 单独断电重启后，原 AP 密码仍可用、用户重连 Wi-Fi 后页面状态恢复，且 RP2350 继续运行并保持静默。未验证 UART 保持连接时任意掉电、手机自动重连、主控复位、新 boot_id 切换或 CAN 负载下恢复。没有发送测试帧或重刷固件；本机证据 `c3-power-cycle-20261205.log` 按 `.gitignore` 留存。

## 1. 独立刷写

### 2026-12-04 C3 / UART 排查进展

- C3 USB 枚举为 Espressif USB JTAG/serial；esptool 识别 ESP32-C3 revision v0.4，并对地址 0x10000 的 830704 字节应用区进行 digest 校验，与当时本机 `firmware.bin` 一致。最初无控制台输出时 ROM 日志显示 `waiting for download`，后续用户正常重启后确认手机可连接 AP、打开管理页并显示主控在线。密码未写入测试日志或文档。
- 手机点击采样时出现 `rp2350_timeout`。RP2350 USB 路径的采样开/关均收到 Ok 且真实状态随之变化，三路保持 Silent；后续用户手机重试后主控 capture 仍 false，累计 link_errors 由 0 增至 20。原 Status 将 USB/UART 的错误合计，尚不能直接区分硬件 framing、COBS 与 CRC 原因。
- 用户确认断电测 C3 GPIO21/TX→RP2350 GP9、两板 GND→GND 均近 0Ω、导通。这排除了测量时的断路，不代表高速信号质量已验证。
- 新增 USB-only 只读 UART 诊断，记录 UART 接收字节、PL011 FE/PE/BE/OE 标志及 USB/UART 各自的协议计数。保留原 921600 baud、状态格式和 CAN 策略；新增 schema/边界/跨语言测试通过，两块目标交叉编译通过。用户刷写后已通过 USB 读取真实诊断包，实际 UART 波特率为 921658。
- 用户焊接 C3 排针后曾出现无热点、USB 无枚举，后报告已修复；具体焊接故障未确认。两板恢复供电后，C3 USB 控制台确认 AP 正常启动。RP2350 基线为 UART bytes=701、good=0、malformed=180、framing=350、breaks=350，重复读取未增长，不能把这些累计历史错误直接归因于本次手机操作。
- 手机随后点击一次“开启采样”，用户确认成功；同时 RP2350 USB 诊断显示 UART bytes 增至 719、good 增至 1、capture 从 false 变为 true，malformed/framing/breaks 均未增加，CRC/overflow/parity/overrun 均为 0。三路 CAN 保持 Silent，本次未请求 CAN 测试发送。此轮验证了手机采样开启命令及 UART 回执路径；原 timeout 当前未复现，具体根因和长期稳定性仍未确认。
- 用户随后报告手机多次采样开关均正常。另完成 300 秒 USB/空闲观察、100 条 USB 采样开关命令及 49 份诊断快照，均无新增 UART/USB 错误、主控重启或丢弃；同时 150 秒 C3 控制台未见重启/崩溃/AP 失败标记。自动开关走 USB，不能替代手机 HTTP/UART 负载测试。本轮结束恢复采样关闭、三路 Silent。完整指标、范围和下一轮 CAN2 接线见 [2026-12-04 验收记录](VALIDATION_20261204.md)。

- [ ] RP2350 型号、Flash、复位和 BOOTSEL 正常，记录芯片修订。
- [ ] C3 实际板型、GPIO20/21 和 USB 数据口正常，记录型号。
- [ ] 无 CAN 模块连接时分别刷写，RP2350 CDC 可读取合法状态，三路均 Silent。
- [ ] C3 控制台能读到热点和密码，手机访问页面，未接 UART 时明确显示主控离线、禁用操作。

## 2. 两板 UART

- [ ] 断电接好交叉 TX/RX 和 GND，各自 USB 供电，确认没有并联两路电源输出。
- [ ] 上电后 C3 页面主控在线，能看到运行时间增长，CRC/超长包计数为零。
- [ ] USB 同时可用，Mac 页面和手机页面均收到主控状态。
- [ ] 拔掉 UART 接收线/关 RP2350，1.5 秒后显示离线；不能继续操作旧状态。
- [ ] 恢复后自动看到新 boot_id，不恢复 Bench 模式。

## 3. CAN0 两节点台架

先只接 CAN0 收发器，另两路 H/L 不接。按 WIRING.md 接 3.3V/GND/TXD/RXD，USB-CAN H/L 对接。

- [ ] 断电检查供电、TXD 电平/上拉、终端配置；仅两个总线端点各有一个 120Ω。
- [ ] USB-CAN 实际协议识别成功，Mac 可打开对应 python-can 后端。
- [ ] **两节点无法只靠 Silent 接收建立被 ACK 的总线。** 若 RP2350 Silent、USB-CAN 是唯一发送者，帧可能不断重传，can2040 也可能不报告成功接收；不是立即判定坏线。
- [ ] 独立台架上安装 GP22→GND，先关闭静默测试总开关，再将 CAN0 设为 Bench，USB-CAN 正常模式并使用相同速率。
- [ ] USB-CAN 用 `can_bench.py --send-test` 发固定 0x710，RP2350 RX 增长，采样可见。
- [ ] 页面点击固定测试帧，Mac 收到 0x700、数据 `54 43 52 00 + 小端计数器`，主控 TX 增长。
- [ ] 停止测试发送，拔掉跳线，CAN0 自动回 Silent；再点击/重放命令不得发送。
- [ ] 关闭/重开浏览器、断开 Wi-Fi，不应造成 CAN 接收主循环停顿。

若需要验证真静默观察，应使用两个其他正常节点互相通信，再把 RP2350 作为第三个观察节点；或使用能独立 ACK 的测试设施。

## 4. CAN1 / CAN2

- [ ] 把 USB-CAN 依次换接两路，分别重复收发；固定测试 ID 为 0x701/0x702。
- [ ] 确认页面总线计数不会串路，三路 H/L 不短接。
- [ ] 同时监测三路需要额外对端/多通道设备，单通道 USB-CAN 只能逐路验证。

## 5. 负载与故障

- [ ] 记录 125k/250k/500k/1M 每种速率的 RX、parse_error、queue dropped、实际接收比例。
- [ ] 三路同时 500k：仅在具备三个对端或负载发生器后验证，不以“可编译三实例”代替。
- [ ] 页面持续轮询、采样开启、Wi-Fi 重连、USB 拔插时比较计数和延迟。
- [ ] RXD/H/L 断线、错误速率、主控复位、C3 重启、跳线拔除后不留下排队测试发送。
- [ ] 确认 can2040 的 error-passive/bus-off 限制，决定是否可继续当前路线或需要硬件 CAN 控制器。

## 6. 车辆观察前的前置资料

用户已确认：中国大陆销售、LRW、2024 年 9 月出厂的焕新版 Model 3 HW4，已购买 X179 线束，具体型号和到货状态待确认。官方资料匹配和线束核对要求见 [VEHICLE_INTEGRATION.md](VEHICLE_INTEGRATION.md)。车机版本、实车接口及线束导通、已购 EAP/FSD 状态、总线抓包仍待确认。完成接入准备后先做静默观察，校验字段、路由、时间基准和恢复边界。当前不提供上路运行或主动 EAP 功能的通过结论。

## 验证记录模板

| 日期 | 两板型号/修订 | 固件版本/哈希 | 接线/速率 | 操作 | RX/TX/错误/丢弃 | 对端收到结果 | 结论/日志 |
|---|---|---|---|---|---|---|---|
| 待到货 | 待填 | 0.1.0 | 待填 | 待填 | 待填 | 待填 | 未验证 |
