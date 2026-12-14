# 2026-12-05 完整软件适配与固件构建验证

本轮没有连接、刷写或操作开发板，未SSH Pi，也未改相邻Auto-KVM项目。USB-CAN独立台架调试仍由另一个会话处理。用户将自行烧录；下面的软件证据不是新增硬件/实车验收。

## 最终检查

- `python3 tools/check.py`通过：20项CTest、26项Python/API；默认ASan/UBSan；vendored来源摘要、两份字段生成器、122个固定上游HTTP入口映射及网页JavaScript语法一致。
- 原生业务测试覆盖配置范围、默认关闭、迟到恢复、共享字段组合、时效/epoch、TLSSC清除、R79定时时隙、换挡/灯光/预热/Torque/Continuous AP等适配。
- 新增异步sink测试覆盖预览/真实入队回执分离、每模块一个待决、错误generation、不重复完成、取消屏障、入队失败与默认执行OFF。新增白名单覆盖旧39B、229短DLC及678。
- 高级模块测试覆盖打灯单次/20ms脉冲/按下释放/CRC/人工抢占、滚轮节拍/清理、窗口等待回执不提前消耗第二帧、一次性服务进入、Mode H参数和固定配置序列化。
- 研究测试覆盖PRE覆盖、POST、Snapshot来源时间、目标过滤、截断、停止后导出及session；系统测试覆盖64条错误环/启动首次事件、有界页与64-bit全量RX时间。
- 更新测试覆盖TPFW项目/板型/schema/CRC/长度/SHA、UF2家族/顺序/地址/DLC等拒绝边界；**不代表真实flash、断电或ROM回滚已验证**。
- C++黄金向量与Python互解，假USB验证ACK/快照sequence，真实localhost HTTP验证专用高级/动作/研究/系统/诊断入口、重复/未知字段和Origin。模拟器不伪造研究、RF、CAN执行或OTA硬件成功。
- 内置浏览器已核对移动宽度布局、默认OFF、高级参数应用、车型设置、“关闭全部”动作、不可用研究/维护能力保持不可用，控制台无错误。临时浏览器关闭。没有把模拟器结果称为C3上板通过。
- `git diff --check`通过；没有修改vendored文件来使测试变绿。上游GPIO默认与断言不一致的opt-in测试仍排除在20项通过项外。

## 交叉编译

| 构建 | 结果 | 制品 |
|---|---|---|
| `sh tools/build_rp2350.sh` | 通过，Pico SDK2.3/Arm GNU14.2/picotool2.3 | 普通UF2与ELF，默认真Silent、OTA写入未启用 |
| `sh tools/build_rp2350_ota.sh` | 通过，同工具链；独立A/B profile、hash/TBYB与递增构建版本 | 可选UF2/ELF、分区installer、RP TPFW |
| `sh tools/build_c3.sh` | 通过，espressif32 6.10/Arduino2.0.17/NimBLE2.3.6 | 应用bin、完整USB镜像、C3 TPFW |

C3最后构建静态RAM 51916/327680，Flash1100292/1966080 bytes。动态BLE/任务/队列/连接内存不在静态数值里，需真实硬件验证共存和三设备承载。RP研究记录器约194560B按需分配，不足时明确失败；没有PSRAM等容量承诺。A/B分区installer经picotool解析并验证hash：A0x2000..0x1f2000、B0x200000..0x3f0000。

制品尺寸/SHA256、实际未提交源快照与基线提交记录在 `dist/release-manifest.json`；用`python3 tools/release_manifest.py --check`复核。源码和构建脚本在共享项目中；没有把脏工作树称为某个已提交版本。发布包为`dist/tesla-port-0.1-20261205.zip`。

## 待硬件验收

本轮新功能都未刷板。依次验证新UART负载/NVS恢复、台架单功能异步发送与TX完成、运行中撤销/输入抢占/模式切换/错误恢复、三路负载、RF/Wi-Fi共存，再独立做两板OTA坏包/中断/掉电/试运行/回滚。C3为应用级回退，进入setup前崩溃需USB救援；RP的TWAI等价限制和实车能力未开放见PORTING.md/OTA.md。

过去的固定帧和跳线硬件结果仍按BRINGUP.md及历史验证文档记录，不能为新业务背书。首次接车前需核对X179针脚和实际供电/总线，并只做静默抓包。
