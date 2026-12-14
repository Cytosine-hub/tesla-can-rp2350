# 2026-12-04 两板通信验收记录

版本仍为 0.1.0 台架开发版。本文记录实际观察，不代表三路 CAN 负载、长期稳定性或车辆功能通过。

## 已验证

- 用户报告 C3 修复后，手机多次关闭、开启采样均正常。首次成功操作同时由 RP2350 USB 确认：UART good 增加，capture 变为 true，错误计数无新增。此前 timeout 本轮未复现，具体根因仍未确认。
- 18:36:37 至 18:41:37（北京时间），RP2350 观察约 300 秒；期间通过 USB 进行 50 轮采样开关、共 100 条命令，全部收到 Ok，且逐条确认实际 capture 状态。命令确认耗时中位数 28.20ms、P95 40.16ms、最大 53.70ms。这是主机 USB 路径的耗时，不是手机 HTTP/UART 的耗时。
- 读取 49 份后续诊断快照。UART 分包、CRC、溢出及硬件 FE/PE/BE/OE 计数均无新增；USB 分包、CRC、溢出及主机解码错误均为 0。主控 boot_id 保持不变；采样到的最大状态年龄 492ms，符合固件约 500ms 的状态推送间隔。
- 历史基线 UART malformed=180、framing=350、breaks=350 全程不变，不能把累计历史值视为本轮新增故障。UART good 保持为 10：自动脚本没有通过 C3 发命令。
- 三路 CAN 全程保持 Silent，RX/TX/errors/dropped 均为 0；主控 stream_dropped=0。本轮没有 CAN 测试发送，也没有 CAN 负载。
- 同期读取 C3 USB 控制台约 150 秒，只统计事件标记：一次打开控制台后的应用信息打印，未发现 ROM reset、Guru Meditation、Brownout、AP 启动失败或凭据保存失败标记。不保存密码或原始控制台内容；无错误日志不等于独立验证了 Wi-Fi 持续可达。
- 结束时恢复原始采样状态 false，三路均 Silent、500 kbit/s；GP22 跳线仍在。未重新烧录固件。
- `python3 tools/check.py` 全部通过：上游摘要、C++ 12 组、Python 12 项及网页 JS 检查。HTTP 测试需允许临时 localhost 监听。本轮仅更新验收文档，没有新增固件代码，因此未重复交叉编译。

原始本机证据为项目根目录 `uart-soak-20261204.log` 和 `c3-console-soak-20261204.log`，按 `.gitignore` 保留在本机，不纳入源代码。

## 下一步：CAN2 独立台架

截至本记录日期需要现场接线，尚未执行。后续更新：2026-12-05 已完成 CAN0↔CAN2 在 500 kbit/s 下双向各一帧测试，详见 [BRINGUP.md](BRINGUP.md) 的当日实测记录；以下保留当时的接线步骤。

1. 两板断电；保持 UART 的 GP8→C3 GPIO20、GP9←C3 GPIO21、GND 共地。
2. CAN2 收发器接 RP2350 GP6→TXD、GP7←RXD、3V3→3.3V、GND→GND。供电沿用已确认可靠的分线方式。
3. 使用已通过基本测试的 CAN0 作对端，只将 CAN0 与 CAN2 的 H→H、L→L 相连，XCAN 和 CAN1 的 H/L 脱离这条测试总线。两端各一个 120Ω；断电检查 H-L 约 60Ω。
4. 接线确认后，再以 GP22 跳线加显式 Bench 模式测试两路；每个方向先只发一次固件固定测试帧，以对端采样和发送成功计数共同确认。CAN0 固定 ID 为 0x700，CAN2 为 0x702。完成后恢复 Silent。

其后依次验证拔跳线回退、C3/RP2350 断线显示与恢复，再安排多速率及负载测试。XCAN 的 Mac/Linux 实际收发仍未通过；本轮结果没有解决该问题。完整分项见 [BRINGUP.md](BRINGUP.md)，功能边界见 [PORTING.md](PORTING.md)。
