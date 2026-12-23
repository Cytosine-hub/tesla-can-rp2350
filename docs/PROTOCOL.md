# RP2350 ↔ C3 / Mac 协议 v1

UART 921600，8N1，3.3V，无流控；RP2350 USB CDC 使用相同二进制协议。USB 波特率设置不代表实际 USB 传输速率。RP2350 USB 不混入文本日志，C3 USB 则用于 Wi-Fi 凭据和开发日志。

每条记录为 `COBS(raw) + 0x00`。raw 所有多字节字段均小端：

| 字节 | 内容 |
|---|---|
| 0 | 版本 1 |
| 1 | 类型1..19，见下方扩展协议表；原Status=1/Command=2/Result=3/Frame=4保持不变 |
| 2..3 | sequence uint16 |
| 4..5 | payload length uint16，最大 256 |
| 6.. | payload |
| 最后 4 字节 | IEEE CRC32，覆盖 header + payload，不含自身 |

超过最大长度的整条记录丢弃，直到下一个 0x00；CRC/版本/长度错误不执行命令。遇到错误后下一条完整记录可独立解析。

## 命令与回执（Command / Result）

Command payload 固定 6 字节：`operation:u8, bus:u8, argument:u32`。

| op | 名称 | bus / argument |
|---:|---|---|
| 1 | GetStatus | 0 / 0 |
| 2 | SetMode | 0..2 / 0=Disabled、1=Silent、2=Bench、3=Vehicle |
| 3 | SetBitrate | 0..2 / 125000、250000、500000、1000000 |
| 4 | SetCapture | 0 / 0或1 |
| 5 | SendTest | 0..2 / 必须为0，固定合成帧 |
| 6 | SetProfile | 0 / 0=Unknown、1=Standard399、2=Legacy39B、3=YL399 |
| 7 | GetLinkDiagnostics | 0 / 0，仅 USB；UART 请求返回 Invalid，HTTP 不开放 |
| 8 | GetFeaturePreview | 0 / 0，USB/UART 只读，Ok 后返回同 sequence 的类型 6 快照 |
| 10 | GetBusinessSnapshot | 0 / 0，Ok 后返回同 sequence 的类型7快照 |
| 9 | SetFeaturePreview | 0 / 已校验的 u32 配置；不改变CAN模式；真实输出由静默测试总开关控制 |

Result 沿用请求 sequence，payload 一个字节：0=Ok、1=Invalid、2=JumperRequired、3=Busy/过期、4=NotBench、5=RateLimited、6=TxQueueFull、7=StorageError（已应用，保存未确认）。C3 配置请求最多等待 900ms，Mac 工具等待 1.2s，超时不自动重复动作。RP2350 的跨核命令超过 500ms 则不执行。

SetMode/SetBitrate 的 Ok 表示驱动切换并完成保存。SendTest 的 Ok 表示进入 can2040 队列，成功发送以后续 TX 计数为准。重启恢复保存的参数。

## 状态包（Status）

每 500ms 推送，新版 payload 为 128 字节，管理端也接受旧版 127 字节（档位未知）。两端不能通过裸结构体 memcpy 交换状态，必须使用 model.hpp 的显式小端编码。升级时先更新 C3，再更新 RP2350，旧版 C3 不识别新增字节。

- 0..15：boot_id、uptime_ms、link_errors、stream_dropped，四个 u32。
- 16..23：bench_jumper、capture、profile、ap_valid、speed_valid、ap_state、hands_on、noa_phase，八个 u8。profile：0 暂停，1 通用固定路由，2 旧版 0x39B 固定路由，3 YL 固定路由，4 按已保存车型和物理总线映射自动读取。SetProfile 参数允许 0..4；旧 C3 不接受 profile=4，须先更新 C3 再更新 RP2350。
- 24..27：speed_kph_x100，i32。
- 28 起三组总线状态，各33字节：mode:u8，然后 bitrate、rx、tx、errors、dropped、last_rx_age_ms、last_id、epoch，八个 u32。
- 127：档位 u8，1=P、2=R、3=N、4=D、255=未知或过期。按已选车型的底盘总线读取 0x118，独立于业务功能开关，时效 1500ms。

last_rx_age_ms=0xffffffff 表示未观察到数据。链路超过1500ms没收到有效 Status 则离线；车辆字段各自也有1500ms有效期。boot_id 改变或 uptime 发生回退时清理旧帧/预览（正常 u32 时钟回绕不算回退）；epoch 改变表示总线驱动重新配置，旧解码状态应失效。

## CAN 帧采样包（Frame）

payload 固定19字节：bus:u8、dlc:u8、flags:u8、id:u32、timestamp_ms:u32、data[8]。flags bit0=extended、bit1=RTR。当前应用拒绝 DLC>8；其他数据不因为数值相同就自动当作已验证车型信号。

采样最多约50帧/秒/链路，不是原总线全部数据。跨核 RX 队列丢弃、协议错误和遥测入队丢弃分开报告；未采样的帧不算遥测队列丢弃。

## USB 链路诊断（LinkDiagnostics）

op=7 是只读诊断，不修改串口速率、采样或 CAN 配置。RP2350 core0 在 USB 链路返回同 sequence 的 Ok Result，随后返回类型 5 的诊断包；UART 和 HTTP 均不提供此命令。未实现 op=7 的旧 RP2350 固件会返回 Invalid。正常推送的 Status/Frame 格式不变，现有 C3 固件无需更新即可与诊断版 RP2350 通信。

诊断 payload 固定 58 字节：byte 0 为诊断 schema 版本 1；byte 1 起依次为 14 个小端 u32：

`uart_baud, uart_rx_bytes, uart_good, uart_malformed, uart_crc_errors, uart_overflow, uart_framing_errors, uart_parity_errors, uart_breaks, uart_overruns, usb_good, usb_malformed, usb_crc_errors, usb_overflow`。

byte 57 为 GP9 的采样电平（0/1）。uart_baud 是 uart_init 返回的实际速率；其余计数从启动累计。UARTDR 的 FE/PE/BE/OE 按带该标志的数据字计数，不是精确的丢失字节数量。USB 工具必须校验 schema、固定长度、电平范围和请求 sequence；超时不复用旧诊断包。诊断不包含原始 UART 字节或凭据，不自动发送到 UART，也不在 CAN core 中执行。

## 决策预览（FeaturePreview，默认关闭）

op9 的 argument：bits0..2=车型（0未选，1YL、2Juniper、3旧Y、4Highland、5旧3），bits3..4=转向灯类型（0未选、1拨杆、2无拨杆），bit5=自动打灯预览开关，bits6..7/8..9/10..11=逻辑 A/B/extra 到物理 CAN0..2 映射，bits12..26=等待 ms（0..30000），bits27..31=稳定等待 s（1..20）。

三路映射必须互不重复。未选车型时必须同时未选转向灯、关闭预览；Highland 需显式选1或2，其余车型只接受拨杆1。拓扑从锁定车型表导出，没有第二个未经校验的来源。默认等待2000ms、稳定10s、车型未选、预览关闭。每次配置或恢复推进业务 generation，清理待决策会话；显式应用配置时由 core0 保存。

类型6 payload 固定48字节，schema=1；所有 u32 小端：

| 偏移 | 内容 |
|---|---|
| 0 | schema=1 |
| 1..3 | vehicle、turn_signal、auto_blinker_preview（0/1） |
| 4..7 | busA、busB、extra、stabilize_seconds |
| 8..11 | delay_ms:u32 |
| 12..35 | generation、observed_frames、decisions、last_decision_at_ms、last_token、snapshot_ms，六个u32 |
| 36..39 | last_direction（0无/1左/2右）、ap_fresh（0/1）、noa_phase（0..3）、armed（0/1） |
| 40..43 | preview_supported=1（仅 AutoBlinker bit0 接入实时预览） |
| 44..47 | actuators=0（旧预览协议兼容字段；真实输出看 SystemState） |

decisions 是预览产生决定的累计次数，与真实 CAN TX 无关；generation 变化时最近方向/token 清零，累计计数保留。core0 读取全部进入 RX 队列的帧进行预览，不受页面50fps遥测限流控制，但仍受 RX 队列丢帧限制。

C3 在有客户端读取旧预览接口时每秒发送一次 op8 并缓存快照，匹配在1500ms以内的读请求或配置请求 sequence；未请求、重复或过期快照不刷新功能在线时间；功能状态与主状态都在1500ms以内才可操作。Mac 的只读查询使用锁串行化请求，匹配 ACK 与快照 sequence，读取前清旧缓存。未实现 op8 的旧主控返回 Invalid 时只禁用该区，原有控制不受影响。HTTP `GET /api/features`、`POST /api/feature-preview`（恰一个十进制 argument 字段）不接受任意帧 ID/数据；原 `/api/command` 仍只允许 op1..6。

当前不提供防重放或密码学认证，sequence 用于请求/回执匹配，不代表授权。HTTP 接口限制本地 Origin，Wi-Fi 使用每设备 WPA 密码，台架发送另受主控实体跳线限制。

## v0.4.2 直连期间暂停重试

`GET /api/wifi` 和 `GET /api/system/c3` 的 `station_retry_paused` 表示自动连接已启用、外部 Wi-Fi 未连通且有设备直连管理热点。暂停期间仍可手动扫描或选定网络连接。仅打开页面或读取扫描结果不会启动扫描。

`GET /api/system/c3` 以 `station_auto_attempts` 和 `last_station_auto_ms` 取代旧版的 `direct_retries` 和 `last_direct_retry_ms`。新字段统计本次开机以来实际发起的自动连接尝试次数及最近一次的启动时刻，单位为开机后的毫秒。开机自动尝试计入，跳过的重试及手动操作不计入。

## v0.4.1 连接与分区诊断

设备页复用 GET /api/system/c3 读取以下信息，首页不增加请求。

- access_via 根据本次 HTTP 请求的本地接口地址确定。ap 代表直连管理热点，sta 代表经外部 Wi-Fi 访问，null 表示无法确认。这仅描述当前诊断请求。
- station_enabled 表示外部 Wi-Fi 自动连接开关。direct_retries 和 last_direct_retry_ms 记录有直连客户端时自动重试外部网络的次数及最近时刻。
- ap_departures 和 ap_last_departure_ms 记录所有客户端离开管理热点的次数及最近时刻，包括主动断开。重启清零，计时与 uptime_ms 相同。

UpdateState 的错误码 13 表示无法确认启动分区。此时能力位和当前运行槽地址为 0，读版本与状态仍可用。协议帧长度和版本保持不变。

## v0.4.0 双板监测

RP2350 每 2 秒随一份 UART Status 发送一份可丢弃的 SystemState 子类型 4。只发往 C3，使用原来的帧长、COBS 和 CRC 校验规则。载荷固定 64 字节，序号独立递增，不是系统命令回包，不能满足 ACK 或停机条件。OTA 期间或发送队列余量不足时跳过。C3 只接收与最近有效 Status 的启动标识和运行时间均一致的样本，切换主控启动标识后丢弃旧样本。旧版主控无需响应额外命令。

| 偏移 | 小端字段 |
|---|---|
| 0–3 | 版本 1、子类型 4、复位来源、标志各 1 B。复位 0 为上电或其他，1 为看门狗机制（可含软件重启），2 为已启用的看门狗复位。标志 bit0 为服务恢复配置，bit1 为业务执行，其余位保留为零 |
| 4–20 | 依次为主控启动标识、运行毫秒、可用堆字节、堆容量字节、主频 MHz，均为 u32 |
| 24–36 | 核 0 和核 1 最长循环间隔、核 1 快照年龄（毫秒，未收到为 UINT32_MAX）、三路端口重新初始化合计，均为 u32 |
| 40–56 | 服务恢复配置变化、原值已符合、策略生成、驱动入队、驱动完成通知，均为 u32 |
| 60–63 | 芯片温度 i16，单位 0.1 °C，INT16_MIN 表示不可用。最后两字节保留为零 |

`GET /api/system/c3` 读取 C3 本地缓存，不等待 RP2350。新增 `heap_size`、`mhz`、`temp_c`、`reset_reason`、`max_loop_ms`、`loop_stalls`、`last_stall_ms`、`restarts`、`rp_restarts`、`counts_pending`。C3 的复位来源用 esp_reset_reason 原始枚举。首次收到主控状态后提供 `rp_uptime_ms`、`rp_status_age_ms`、`rp_dropped`、`rp_decode_errors`，检测到启动标识改变后提供 `rp_change_seen_ms`。有匹配样本时返回 `rp_health`，其中 `age_ms` 是距 C3 收到样本的时间。诊断报告把超过 4.5 秒或主控离线时的样本标为过期。没有有效温度、计数或样本时省略对应字段。设备掉线时读取旧数据仅供诊断，不能授权业务、维护或升级操作。

## C3 仪表盘和导航蓝牙

v0.3.9 扩展只读 `GET /api/system/c3`。统计在 C3 重启后清零，时间戳与 `uptime_ms` 使用同一 32 位毫秒时钟，有相应事件后才有效。页面使用无符号差值估算本地发生时间。

| 字段 | 含义 |
|---|---|
| `wifi_disconnects`、`wifi_last_disconnect_ms`、`wifi_last_reason` | STA 获取 IP 后发生断开的次数、最近时刻及原因码。连续连接失败不重复计数，主动切换也可能计入 |
| `http_longest_ms`、`http_slow_500ms`、`http_last_slow_ms` | HTTP 主循环单次处理最长耗时、耗时至少 500 ms 的次数和最近一次开始时刻，不含整个分段下载所需时间 |
| `http_asset_failures`、`http_incomplete_headers` | 网页或配置描述文件传输失败次数、未收完整的短请求头被释放次数 |
| `rp_linked`、`rp_status_timeouts`、`rp_last_timeout_ms`、`rp_max_gap_ms` | C3 观察到的主控在线状态、有效状态包间隔超过 1,500 ms 的次数、最近一次越过期限的时刻及最长间隔。首次收到状态前不计超时，同一次中断只计一次 |
| `uart_errors` | C3 串口解码 CRC、格式与溢出错误合计 |

C3 v0.3.4 通过 `GET /api/status` 的 `X-Dashboard-Compact: 1` 请求头选择首页精简回复，返回 `compact: true`。不带该头时仍返回完整状态。横屏首页还带 `X-Dashboard-Screen: home` 续订导航。该头用于 `GET /api/business` 时只读一次配置，不启动周期查询。C3 的 `/api/business/schema` 和 `/api/advanced/schema` 采用 `Content-Encoding: gzip`，浏览器自动解压。自写 HTTP 客户端按响应头解压后再解析 JSON。USB 管理端保持原格式。

从 v0.3.6 起，精简状态请求可加 `X-Dashboard-Init: 1` 查询引导步骤 `setup_step`（`password`、`wifi`、`ready`）。仅无请求体的 HTTP/1.1 精简状态 GET 可保持连接，最多同时保留两条，空闲超时 2 秒。客户端须允许服务器关闭连接。`GET /api/system/c3` 提供累计读取、连接复用、写入失败计数 `dashboard_reads`、`dashboard_reused`、`dashboard_write_failures`，以及临时关闭 STA 省电的状态 `dashboard_awake`。

`GET /api/navigation` 返回 `state`、`configured`、`paired`、`busy`、`editable`、`can_forget` 及 v0.3.7 起的 `ble_error`。错误码为 NimBLE 最近一次失败时提供的值，0 不保证成功。只有通过认证后成功读取 DriveState 才会保存配对。有效导航期间横屏精简状态按可用性提供 `navigation.active`、`km`、`minutes` 和 `arrival_percent`。离线或摘要过期时省略整个对象。

`POST /api/navigation` 接受不超过 96 字节的表单，配对传 `action=pair` 和 `vin`（已有记录可留空），清除传 `action=forget`。202 仅表示入队。操作前须完成初始密码修改，主控在线，车辆停在 P 挡，且未在维护。车速信号有效时还须为零，信号缺失时不能据此推断车速。清除限直连管理热点。通过 STA 配对要求连接到 C3 的 STA 地址、同一子网、Host 为本站 IP 或已注册的本地域名、浏览器提供的 Origin 与本站匹配，并带 `X-Dashboard-Screen: devices`。HTTP 不提供客户端身份认证，只在可信网络中使用。

## 业务配置与快照（BusinessConfig / BusinessSnapshot）

类型8的普通配置是固定96字节参数（byte0 schema=1；57个字段小端紧凑排列，尾部保留零）。唯一字段表为 `tools/business_schema.json`，生成C++/Python描述符；`GET /api/business/schema`给页面同一表。未知schema、尾部非零、字段越界、掩码不支持、车型/转向灯或重复总线映射一律Invalid；拒绝时旧配置不变。Continuous AP需对应车型支持的方法。配置不含任何CAN ID或待发字节。

兼容旧 C3 参数迁移使用同类型的100字节变体：前96字节必须关闭所有预览，末4字节为预期generation。RP 在 core0 应用前要求尚无主控业务配置、generation 匹配、当前车型未指定且预览关闭。普通HTTP/API不接受这个尾字段。

类型7固定254字节：

| 偏移 | 内容 |
|---|---|
| 0..95 | 完整96字节配置 |
| 96..131 | generation、snapshot_ms、observed_frames、decisions、preview_supported、actuators、last_features、last_id、last_decision_ms，9个u32 |
| 132..135 | last_dlc、last_bus、ap_state、ap_fresh，4个u8 |
| 136..143 | last_data[8] |
| 144..231 | 22组累计决定数，每组u32 |
| 232..253 | 22组原因u8：0关闭/1等待/2本代有预览/3车型不支持/4输入过期/5自动停止/6冲突 |

支持掩码是全部22位去除 bit18（保留，C3 v0.3.5 已移除 S3XY），旧 actuators 字段恒0，不能推断无物理输出；真实输出看 SystemState.silent/execution。累计数从启动保留，最近决定随配置/epoch清零；最后一帧可能只是方向意图（id=0,dlc=0），不表示发送。每次输入可能产生多项提案，快照只保留最后一项与累计数，并非完整提案日志。

类型8返回同sequence Result，成功后再返回类型7；op10同样先ACK再快照。C3 按需每秒查询，保留 1500 ms 新鲜度与 sequence 门控；Mac查询串行等待匹配快照，旧固件Invalid时禁用业务区。旧op9仍支持，但会把整套预览掩码设为自动打灯单项。

`GET /api/business`返回JSON快照；`POST /api/business`恰一个表单字段 `settings`（192个十六进制字符）。Mac管理端还接受完整57字段JSON；C3只接受固定hex表单，Origin策略与原命令相同。RP2350 统一保存业务和高级参数（含开关），手机页面及 Mac USB 直连共用此配置。成功回执在保存完毕后发出。Result 7（StorageError）表示本次运行已应用、持久化未确认，HTTP 返回 500 与 `settings_save_failed`。

## 旧版按钮预览动作（BusinessAction）

C3 v0.3.5 已移除蓝牙按键事件来源。手动操作仍沿用类型 9 的报文布局。以下蓝牙事件说明仅适用于旧版固件。


类型9仅从C3 UART受理，固定28字节；USB同类包返回Invalid。byte0 schema=1；1/2/3为slot(0..2)/gesture(1..3)/action；4/8/12/16/20各u32为期望RP boot_id/config generation、C3 boot_id、BLE session、event token；24为age:u16≤500ms，26/27保留零。字段小端。

支持的action为1/2/8/9/10/13/14，对应 PORTING.md 的预览处理；不携带CAN报文。不支持的动作或前置条件失败返回Invalid。RP对最近32个动作键去重并在处理前消费键，失败不等待条件变化重试。C3还要求实际加密/身份/订阅/握手READY和单独动作授权，过期或旧连接不入桥接。动作桥接没有自动重试，ACK后主动刷新业务generation再处理后续动作。

这是有界重复过滤，不是认证或持久化防重放。C3按本地时钟计算age，RP不能独立证明跨设备通知时间。动作执行受当前静默测试开关、车型、时效和驱动门控约束。

## 旧版 C3 按键 HTTP 接口（v0.3.5 已移除）

`GET /api/buttons`返回真实worker/配对槽/扫描/手势/最后动作结果；Mac端返回`supported:false`。`POST /api/buttons`为严格表单：op0关闭/1开启/2扫描；op3配对需slot、found；op4连接/5断开/6移除需slot；op7保存映射需slot、single、double、long；op8授权预览动作/9撤销只含op。映射只接受0或支持的action号。worker请求202仅表示入队，实际结果以槽状态为准。配对请求必须选30秒内的扫描结果和空槽。


## 扩展协议（本轮）

所有字段小端、包头sequence与CRC32沿用v1。PacketType有效范围1..19。基础BusinessSnapshot/Config保持旧布局；新增解码拒绝未知schema/非法范围/非零保留位。

| 类型 | 内容 | 最大payload |
|---|---|---:|
| 9 BusinessAction | boot/configGeneration/C3Boot/BLESession/token/age/slot/gesture/action，闭集1..24 | 28 |
| 10 AdvancedConfig | 固定高级配置128 bytes；C3原子恢复模式为Business96+Advanced128+expectedGeneration4 | 228 |
| 11 AdvancedSnapshot | 高级配置、同一generation和模块状态/计数 | 192 |
| 12/13 ResearchCommand/Data | op0状态/1开始/2停止/3清空/4标记/5记录页/6片段页；每页最多8项 | 244 |
| 14/15 SystemCommand/State | 固定12-byte请求及状态/错误journal/启动事件页 | 212 |
| 16 FullFrame | session、记录序号、epoch、64-bit软件IRQ微秒时间、原19-byte Frame | 39 |
| 17/18 UpdateCommand/State | schema/op/boot/session/offset16-byte头+最多224数据；固定48-byte状态 | 240 |
| 19 Telemetry | schema/page/count/total/generation头8 bytes + 每项int32值/u32年龄；两页 | 200 |

Command op11查询AdvancedSnapshot，op12执行闭集动作1..24，op13查询Telemetry page0/1。普通网页/api/command仍只允许原1..6，新增能力使用专用端点。

UpdateCommand op6 只读查询版本，与 op0 一样要求 boot、session、offset 和数据长度均为零。成功时返回 48 字节 UpdateState schema 2，偏移 28..31 是构建 UTC 秒，32..34 分别是主版本、次版本和修订号，35..47 必须为零。op0..5 仍使用 schema 1，32..47 全零。旧 RP 明确拒绝 op6 时，C3 退回 op0 查询能力。

`GET /api/update` 按板返回 `c3_version`、`rp_version` 及对应的 `*_build_epoch`、`*_updated_epoch`。旧 RP 不提供版本号时省略 `rp_version`。更新记录缺失时 `*_updated_epoch` 为 0。`POST /api/update/arm` 支持可选的 `epoch` 字段，取浏览器当前 Unix 秒数，仅供显示。升级包格式、校验与停机要求保持原样。

System op0状态、1Hold、2ResumeSilent、3RP重启、4USB全量RX开(mask1..7，USB专用)、5关、6清统计、7重新初始化为Silent、8释放已停止研究内存、9错误journal开关、10错误页、11旧执行入口（0等同开启静默测试，1返回Invalid）、12恢复RP默认参数（须Hold）、13启动事件页、14静默测试开关（argument=1开启静默，0切为真实输出）。op0/10/13只读；其他操作须带当前boot_id，所有业务的真实输出由op14统一控制；固定合成帧另需Bench及实体跳线。Hold/Resume/重建/重启/统计/静默测试切换请求由core1 ACK后返回SystemState；flash更新须先得到Hold ACK。

C3 对 op8、op10、op11 分别缓存，页面 GET 后保留该类查询 2600 ms。冷缓存或已过期时，若成功发送新查询，HTTP 处理最多等待 80 ms。蓝牙和旧参数迁移可独立保持必要查询。系统、更新、遥测和研究命令共用单个同步回执槽，主控重启使其失效。OTA 准备、上传开始和回滚均须重新查询停机状态，要求本次成功 ACK 和同一启动会话的有效状态包。

`GET /api/system/c3` 的 `free_heap`、`min_free_heap`、`largest_free_block` 分别为当前空闲堆、启动后最低空闲堆和当前最大可分配连续块，单位为字节。研究元信息 `memory_bytes` 返回当前已分配的记录区与快照缓存大小，不含分配器开销。

Research记录kind：0真实RX、1状态快照（含原source_ms）、2预览、3驱动拒绝、4驱动入队接受。4不是TX完成。元信息报告PRE/归档容量、覆盖、丢弃、截断、完整片段和session；导出须停止且session一致。回放工具只把kind0作为真实输入。

C3: /api/advanced/schema、/api/advanced，/api/action，/api/research与/page、/segments，/api/system/rp、/journal?index、/boot?index，/api/telemetry?page，/api/wifi，/api/system/c3，/api/update[/arm,/rollback]。System/C3 op1重启，op2清设置保留BLE，op3异步清BLE/设置再重启；结果看GET /api/system/c3。

仅旧版按键接口支持 BLE op10(slot/name)、11(slot/enabled)、12(enabled全局自动)、13(slot握手)、14清全部设备、15清日志；GET /api/buttons/log.csv导出有界日志。注册表schema2=188bytes兼容旧schema1=104bytes；C3 保存无线开关及动作授权。主控须在线且业务状态新鲜才接受按钮动作。蓝牙 HTTP 202 表示 worker 操作已入队。

`GET /api/wifi/ap` 返回当前热点名称和是否可编辑。`POST /api/wifi/ap` 从 C3 管理热点接收 `ssid` 和 `password` 两个表单字段。名称支持 1–32 字节 UTF-8，密码支持 8–63 位可打印 ASCII，传空密码沿用当前密码。名称和密码一并写入 C3 的 NVS，写入确认后返回 HTTP 202 并重启 C3。API 响应只提供热点名称和状态。

`GET /api/wifi` 还返回 `local_hostname`（`zzb.local`）及 `mdns_ready`。C3 使用 mDNS 宣告 HTTP 服务，STA 继续使用 DHCP。网页在连接成功后显示固定域名及当前 IP，域名解析依赖客户端和局域网的 mDNS 支持。

首次引导版本的 `/api/wifi` 同时返回实际 AP 状态 `ap`、`password_change_required` 和 `ap_close_seconds`。初始密码未更改时，`POST /api/wifi` 返回 `change_hotspot_password_first`；`POST /api/wifi/ap` 不接受继续使用初始密码。热点配置增加引导版本字节，旧版配置首次启动迁移到公开初始热点，并清除旧 STA 设置，后续不重复迁移。从 v0.4.1 起，ap_close_seconds 固定为 0。STA 获得 IP 后关闭 AP，断开时恢复 AP。关闭自动连接或移除最后一组网络后保留 AP。自动重试间隔为 60 秒。

更新包和试运行边界见OTA.md。协议CRC、序号和TPFW SHA均不构成固件来源认证。网页同源策略允许AP或已连接STA的实际IP，以及mDNS启动成功时的固定域名`zzb.local`，不接受任意Host；Origin仍须与请求Host相符。


### 静默测试状态扩展

SystemState 状态包仍为64字节，payload[2]的 bit5 为静默测试状态，bit6 标识支持静默总锁，bit7 标识支持关闭静默后全业务真实发送。bit4 execution 表示真实业务 sink 已启用；它不代表任何功能必定已发送或车辆已接受。新管理端要求 bit6/bit7 同时存在才允许切换，避免误把旧“只解锁但不接通发送”的固件当成新版。旧管理端会拒绝新状态包，需配套升级 RP2350/C3/主机工具。

op14 需携带当前 boot_id、argument 严格为0或1，沿用 COBS+CRC32、sequence 回执及500ms跨核时效。关闭时所有非Disabled端口转Vehicle，保留各路bitrate；开启时所有非Disabled端口转Silent。双向切换均清队列、变更epoch，不补发旧帧。Hold期间拒绝关闭静默测试；重启、Resume、Reinitialize恢复开启。详情见 [SILENT_TEST.md](SILENT_TEST.md)。

## 服务恢复扩展（v0.4.3）

AdvancedSettings 仍为 128 字节、schema 1，AdvancedSnapshot 仍为 192 字节。原保留字节 84 为 service_restore_mode，允许 0..3，默认 0；85 为 service_restore_burst，允许 0..1，默认 0。原字段位置不变，旧配置的保留字节为零，会恢复默认行为。0/1 模式分别使用 (byte0 & 0xC0) | 0x1B/0x12，2/3 模式分别使用 (byte0 & 0xF8) | 3/2。

SystemCommand op15 控制一次临时记录，argument 0 释放、1 分配并开始、2 冻结。op16 按 argument 0..64 读取分页。均需当前 boot_id，沿用 CRC 和 sequence 回执，不写 Flash。HTTP POST /api/system/rp 的 op15 必须显式提供 argument，GET /api/system/service?index=0 用于分页。开始记录还须已配置车型，分配失败或已有记录返回 Busy。

响应为 SystemState 子类 4，20 字节头，随后最多八条 16 字节记录。头部字节 2 为条数，3 为记录长度，4..7 boot_id，8..11 index，12..15 total（最多64），16 的 bit0 表示记录中、bit1 表示缓冲已分配，17..19 保留为0。记录的 0..3 为源时间、4..7 为总线 epoch、8..13 为六字节原始0x331、14 为物理总线、15 保留为0。下载前先冻结，分页期间核对 boot_id 与总条数。记录仅存在主控 RAM 中，浏览器离开页面时请求释放，丢失释放请求时由主控租期兜底。

远光爆闪新增 Business 字段 `lighting_strobe` 和 `lighting_strobe_gesture`（偏移 71、72，均为 0/1，默认 0）；业务配置仍为 96 字节。动作 23 为启动一次，24 为停止，使用原有 CRC32、回执及会话门控。旧固件需先关闭两个新增选项再回退。

唤醒免重启开关新增 AdvancedSettings 偏移 86 的 `service_restore_wake`（0/1，默认 0）。128 字节及原字段位置不变。原车 0x331 缓存仅在 RP2350 的 CRC 设置日志保存，使用高级配置区域的 Flash 专用保留字节 112..123，USB/UART 传输中的同一段保留为零。回退旧固件前关闭唤醒补发和前版新增灯光开关，确保新字段及 Flash 专用缓存清零。

AdvancedSnapshot（192 字节）新增只读状态：182 为缓存状态（0 无、1 RAM、2 已持久化、v0.4.7 的 3 表示 RAM 与 Flash 存在差异、待更新），183 为唤醒窗口标志，184..185 为窗口补发尝试数（0..600），186 为缓存写入失败标志。v0.4.8 中 187 为爆闪状态（0 关闭、1 等待输入、2 就绪、3 等待释放、4 运行），188 为结束原因（0 无、1 完成、2 手动、3 模板过期、4 冲突、5 发送失败、6 原车输入、7 配置或总线变化），189..190 为本次发送受理数，191 保留为零。

v0.4.6 新增 Business 字段 `lighting_strobe_duration`（偏移 73，0/1/2 分别对应 2.8/5/10 秒，默认 0），业务配置仍为 96 字节。回退旧固件前设为默认时长。
