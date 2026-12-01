# RP2350 ↔ C3 / Mac 协议 v1

UART 921600，8N1，3.3V，无流控；RP2350 USB CDC 使用相同二进制协议。USB 波特率设置不代表实际 USB 传输速率。RP2350 USB 不混入文本日志，C3 USB 则用于 Wi-Fi 凭据和开发日志。

每条记录为 `COBS(raw) + 0x00`。raw 所有多字节字段均小端：

| 字节 | 内容 |
|---|---|
| 0 | 版本 1 |
| 1 | 类型：Status=1 / Command=2 / Result=3 / Frame=4 |
| 2..3 | sequence uint16 |
| 4..5 | payload length uint16，最大 256 |
| 6.. | payload |
| 最后 4 字节 | IEEE CRC32，覆盖 header + payload，不含自身 |

超过最大长度的整条记录丢弃，直到下一个 0x00；CRC/版本/长度错误不执行命令。遇到错误后下一条完整记录可独立解析。

## Command / Result

Command payload 固定 6 字节：`operation:u8, bus:u8, argument:u32`。

| op | 名称 | bus / argument |
|---:|---|---|
| 1 | GetStatus | 0 / 0 |
| 2 | SetMode | 0..2 / 0=Disabled、1=Silent、2=Bench |
| 3 | SetBitrate | 0..2 / 125000、250000、500000、1000000 |
| 4 | SetCapture | 0 / 0或1 |
| 5 | SendTest | 0..2 / 必须为0，固定合成帧 |
| 6 | SetProfile | 0 / 0=Unknown、1=Standard399、2=Legacy39B、3=YL399 |

Result 沿用请求 sequence，payload 一个字节：0=Ok、1=Invalid、2=JumperRequired、3=Busy/过期、4=NotBench、5=RateLimited、6=TxQueueFull。C3 请求等待 350ms，Mac 工具等待 600ms，超时不自动重复动作。RP2350 的跨核命令超过 500ms 则不执行。

SetMode/SetBitrate 的回执表示驱动切换完成。SendTest 的 Ok 仅代表进入 can2040 队列，成功发送以后续 TX 计数为准。参数重启后恢复默认。

## Status

每 500ms 推送，payload 固定 127 字节。两端不能通过裸结构体 memcpy 交换状态，必须使用 model.hpp 的显式小端编码。

- 0..15：boot_id、uptime_ms、link_errors、stream_dropped，四个 u32。
- 16..23：bench_jumper、capture、profile、ap_valid、speed_valid、ap_state、hands_on、noa_phase，八个 u8。
- 24..27：speed_kph_x100，i32。
- 28 起三组总线状态，各33字节：mode:u8，然后 bitrate、rx、tx、errors、dropped、last_rx_age_ms、last_id、epoch，八个 u32。

last_rx_age_ms=0xffffffff 表示未观察到数据。链路超过1500ms没收到有效 Status 则离线；车辆字段各自也有1500ms有效期。boot_id 改变清理旧帧；epoch 改变表示总线驱动重新配置，旧解码状态应失效。

## Frame

payload 固定19字节：bus:u8、dlc:u8、flags:u8、id:u32、timestamp_ms:u32、data[8]。flags bit0=extended、bit1=RTR。当前应用拒绝 DLC>8；其他数据不因为数值相同就自动当作已验证车型信号。

采样最多约50帧/秒/链路，不是原总线全部数据。跨核 RX 队列丢弃、协议错误和遥测入队丢弃分开报告；未采样的帧不算遥测队列丢弃。

当前不提供防重放或密码学认证，sequence 用于请求/回执匹配，不代表授权。HTTP 接口限制本地 Origin，Wi-Fi 使用每设备 WPA 密码，台架发送另受主控实体跳线限制。
