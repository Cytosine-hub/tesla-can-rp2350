# 两板更新与回滚

已在 C3 硬件上验证 v0.3.0 至 v0.3.1 的 OTA 上传、读回、重启和试运行确认。此次未升级 RP2350，断电与回滚仍待验证。首次安装仍需 USB 刷写。

## 文件与首次安装

- RP普通台架版：`dist/rp2350/tesla_can_rp2350.uf2`，原有BOOTSEL拖拽方法，不更改为A/B布局。
- RP可选A/B版：先BOOTSEL拖入`dist/rp2350-ota/partition_installer.uf2`，重新进入BOOTSEL，再拖入同目录`tesla_can_rp2350.uf2`。**安装分区会覆盖原RP应用布局，首次安装必须USB；仅用于本项目的4MB RP2350板。** 之后网页更新使用同目录`tesla_port_rp2350.tpfw`。
- C3首次USB（覆盖NVS，可能重置热点密码/配对）：`dist/esp32-c3/tesla_port_c3_full.bin`写0x0，保留现有4MB/min_spiffs双应用分区布局；后续OTA只用`tesla_port_c3.tpfw`，不能上传full.bin或bootloader。

A/B布局由picotool离线验证：A `0x2000..0x1f2000`，B `0x200000..0x3f0000`，每区1984KiB。更新程序只能让ROM选非当前分区，不能由HTTP指定flash地址。普通RP固件没有启用OTA写入，能力查询为0。

## 网页更新

首次升级到联网引导版 C3 固件后，旧热点和 STA 设置会一次性重置。请连接 `TCAN` / `admin123456`，打开 `http://192.168.4.1` 修改热点密码，再重连并配置 Wi-Fi。以后重启及升级保留新配置。Wi-Fi 连上 30 秒后关闭 AP，维护/OTA 期间暂停计时。

1. 断开车辆，只在台架上保持可靠供电。在“设备 → 设备维护”点“停机并暂停功能”，确认CAN已停机。
2. 研究记录先停止；RP更新开始会释放记录内存。关闭蓝牙动作授权。
3. C3 管理页面“设备 → 固件升级”选板型和对应`.tpfw`，点“授权并上传选定固件”。授权60秒过期；页面和两端都校验板型/项目/大小，逐块CRC+ACK，整包SHA256，C3另读回应用分区校验。
4. 两板都升级时，先更新 C3，等热点恢复、C3 试运行结束，再确认 RP 仍处于停机状态并更新 RP。
5. RP 重启后核对页面报告的版本、CAN 模式和业务开关。配置持久化版本会恢复已保存的设置，空白配置的静默测试默认关闭。

中断或失败不应发布未校验镜像。RP先收到core1停机ACK，halt core1后才由core0擦写非当前区，IMAGE_DEF首页最后写入；超时/中断返回维护Hold。C3写备用应用，`esp_ota_end`验证后才选为启动分区。TPFW的CRC/SHA提供传输完整性和项目误刷检查，**不是固件签名或来源认证**；本版未配置安全启动或OTP回滚版本。

## 试运行与回滚

RP使用ROM TBYB，启动基本初始化成功且core1尚未启动时显式buy；没有buy时由ROM试运行看门狗回退。A/B构建版本用构建UTC秒编码的major/minor区分新旧。手动回滚在维护Hold下请求另一分区Flash Update Boot；若是版本降级，ROM buy可能擦除被替换的较新分区首页，这是ROM行为，不承诺两区永久保留。

C3使用应用级试运行：新分区第一次进入setup后标记attempted，运行10秒且AP正常/堆空间足够再确认；该窗口应用崩溃/看门狗复位后的下次setup会选择previous分区。它**不是引导程序级自动rollback**：如果镜像在进入setup以前就反复崩溃，需USB救援。手动回滚也需要备用分区有效且主控Hold。首次USB安装尚无previous应用，回滚不可用。

## 构建与来源

```sh
sh tools/build_rp2350.sh
sh tools/build_rp2350_ota.sh
sh tools/build_c3.sh
python3 tools/firmware_package.py dist/rp2350-ota/tesla_port_rp2350.tpfw
python3 tools/firmware_package.py dist/esp32-c3/tesla_port_c3.tpfw
```

实现依据：[Raspberry Pi官方OTA示例](https://github.com/raspberrypi/pico-examples/tree/master/pico_w/wifi/ota_update)、Pico SDK2.3 ROM flash/partition/TBYB接口、[Espressif ESP-IDF OTA接口](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32c3/api-reference/system/ota.html)。硬件可靠性结论须待中断、电源循环及坏镜像测试后记录。

## 上传失败的诊断

旧版 C3 在上传结束时会把此前的授权、包头、RP 开始、数据块错误覆盖为 `image_incomplete`。因此旧提示不能单独确定失败阶段。修复后的 C3 保留第一个错误，失败响应附带已确认接收的载荷字节数、包头声明大小、RP 错误码和命令回执码。RP 错误码在收到对应状态回执时有效，-1 表示没有收到，不能解释为写入成功。

- `rp_begin_rejected_partition_or_hold` 表示 RP 未接受开始更新。核对维护停机、研究记录状态、A/B 分区能力及串口回执。
- `rp_chunk_rejected` 表示某块数据未获成功回执。RP 错误码 3 为偏移或长度，4 为 SHA 启动，5 为 UF2 块格式，6 为 Flash 擦写或读回，8 为更新空闲超时。错误码 0 只表示 RP 没有上报上述内部错误，仍需结合回执和串口状态判断。
- `image_incomplete` 表示尚未开始接收有效镜像，或已确认的载荷长度不等于声明长度。
- `rp_commit_failed` 表示最终提交未获成功回执。RP 错误码 7 为整包哈希不匹配，6 为首页写入或读回失败。

诊断修复已通过假的 UART/Flash/SHA 接口回归测试，覆盖失败原因保留、不完整包不提交和完整包提交。尚未复现用户设备上的本次失败，不将错误提示修复视为硬件 OTA 验收通过。

## 2026 年 12 月 10 日分区选择修复与版本显示

ROM 的 get_uf2_target_partition 成功返回目标分区编号（大于等于零），失败才返回负数。旧代码将 B 分区编号 1 当作失败，导致开始更新被拒绝，接收字节数保持零。现已改为只拒绝负数，并保留目标不能为当前分区及容量检查。此修复在 RP 应用内，受影响设备需先通过 BOOTSEL 安装修复版应用 UF2，无需重装分区表。

新增测试执行真实 OTA command 逻辑并模拟 ROM 返回值，验证目标 B 编号 1、目标 A 编号 0、负数拒绝、当前分区保护与未停机拒绝。尚未完成修复版硬件 OTA 验证。

## 版本和更新时间

从 v0.2.0 起，“设备 → 固件升级”和“设置 → 关于”分别显示两块板实际报告的版本。发布时修改根目录 [VERSION](../VERSION)，按主版本、次版本、修订号排列，三段各为 0 到 255。RP 的 A/B 引导排序仍使用构建秒数。旧主控只提供构建时间时，页面显示“旧版未提供版本号”，保留原有 OTA 能力。

新版 C3 管理页授权上传时从手机或电脑获取时间。校验并提交成功后，C3 将提交时间按板型和目标分区保存在本地。重启后只展示运行分区的记录。请先确认手机或电脑时钟正确，无需联网校时。页面统一按北京时间显示。

旧版 C3 首次升级至此版、USB 安装或时间记录缺失时，页面会明确显示“构建时间”。只有通过新版管理页上传并留下有效记录时才显示“更新时间”。本次从旧版升级时，请先更新 C3，重新加载管理页后再上传 RP2350。
