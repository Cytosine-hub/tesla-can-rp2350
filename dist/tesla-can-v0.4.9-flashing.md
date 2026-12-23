# 本版固件与用户USB烧录

空白配置下静默测试关闭，CAN 默认 500 kbit/s 实车收发，各业务、BLE/STA 和记录初始关闭。两板配套更新后，正常重启恢复保存的配置。整片 Flash 擦除会清除所在板的设置。首次更新后可在独立台架核对启动配置。本次配置恢复功能仅完成离线测试与构建。详见 [静默测试与实车输出](SILENT_TEST.md)。

## RP2350：普通 UF2（4 MiB Flash）

文件：`dist/rp2350/tesla_can_rp2350.uf2`。

1. 断开RP USB，按住BOOTSEL，再接Mac，看到RP2350启动盘后松开。
2. 把该UF2复制到启动盘，等待自动重启，不需要串口工具。
3. 接回C3 UART，共地，手机连接原TeslaPort热点。普通版本支持 USB 管理和配置存储，OTA 能力为 0 是预期行为。

可选完整A/B OTA版是另一个布局，不混用普通UF2。按[OTA.md](OTA.md)先安装分区，再拖入`dist/rp2350-ota/tesla_can_rp2350.uf2`；只用于确认4MB flash的本项目RP2350板。

## ESP32-C3

已有本项目C3固件且分区未改变时，推荐更新`dist/esp32-c3/firmware.bin`，写入`0x10000`以保留NVS。首次安装/恢复才用`dist/esp32-c3/tesla_port_c3_full.bin`写`0x0`；完整镜像会覆盖中间NVS区域，原 AP 密码、配对和待迁移参数可能被清除。完整文件包含本项目C3 bootloader、分区、boot_app0和应用；**不能写到RP2350或Pi/Auto-KVM硬件**。

先列出端口，只连接C3时最容易确认：

```sh
.venv/bin/python -m serial.tools.list_ports
```

使用已安装的esptool（没有时在项目venv安装`esptool`），将下面带引号的`C3实际端口`替换成当前确认的完整C3端口路径。不要沿用历史端口号推断设备：

```sh
.venv/bin/python -m esptool --chip esp32c3 --port "C3实际端口" --baud 460800 write_flash 0x10000 dist/esp32-c3/firmware.bin
```

上面的应用升级保留已有AP密码/配对；首次完整安装请把偏移/文件改成0x0和tesla_port_c3_full.bin，之后用USB控制台读取新密码。如未进入下载模式，按该开发板的BOOT/RESET步骤再执行；不要改变RP接线或给GPIO输入5V。新AP密码只在C3本地USB115200控制台打印，不会从网页/API返回。

后续C3网页更新只上传`dist/esp32-c3/tesla_port_c3.tpfw`。`firmware.bin`是应用而非完整USB镜像，`.tpfw`是网页专用包，二者用途不同。

## 烧录后的第一轮验收

1. 手机管理页显示主控在线；反复开启/关闭采样，命令应确认，不能timeout。
2. 在独立台架保存静默测试开启、一个端口停用和一项业务配置。两板断电再上电，核对配置恢复。继续核对静默关闭和无线、采样、记录设置的恢复。
3. 在独立台架逐个验证原固定合成帧、GP22拔除与重启。未接的CAN口设Disabled。
4. 业务先用真实 RX 抓包离线回放，再在静默测试下核对预览。实际发送完成以 TX 计数为准。
5. A/B OTA的坏包、上传中断、断电和回滚独立验收，通过后再记录，不能以编译成功替代。

完整功能、已知驱动差异和历史硬件结果见PORTING.md；制品SHA256及本轮测试记录见VALIDATION_20261205_OFFLINE.md。
