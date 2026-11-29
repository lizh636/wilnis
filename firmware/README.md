# 感知板固件（firmware/）

ESP32-S3 固件：采集传感器 → 本地判断 → 排风/声光报警/继电器 → 巴法云 MQTT 上报 + 声学桥。

> 本项目基于 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)（MIT）扩展：
> - 板级目录：`main/boards/alientek/atk-dnesp32s3m-wifi/`（本项目主要改动都在这里）
> - 上游原始 README 保留为 `UPSTREAM_README.md`

## 编译

需要 ESP-IDF **v6.1**（含 ESP32-S3 工具链）：

```bash
cd firmware
source ~/esp/esp-idf/export.sh
python3 scripts/build.py alientek/atk-dnesp32s3m-wifi --name atk-dnesp32s3m-wifi
```

产物：`build/xiaozhi.bin`。

## 烧录两个 OTA 槽

设备分区表里 `ota_0 = 0x20000`、`ota_1 = 0x410000`（**以你自己设备的分区表为准**）：

```bash
cd build
python3 -m esptool --chip esp32s3 --port /dev/cu.usbmodem11301 --baud 460800   write_flash -z --flash_mode dio --flash_freq 40m --flash_size 16MB   0x20000 xiaozhi.bin 0x410000 xiaozhi.bin
```

## 配置

改 `main/boards/alientek/atk-dnesp32s3m-wifi/config.h`：

| 宏 | 说明 |
|---|---|
| `BEMFA_UID` | 巴法云用户私钥（占位符，填自己的；勿提交真实值） |
| `BEMFA_*_TOPIC` | MQTT 主题名（示例 `labsensor004*`，改成自己的） |
| `WATER_ALARM_PCT` / `AIR_*` / `SMOKE_ALARM_LEVEL` | 传感器阈值 |
| `RELAY_UART_ENABLE` / `RELAY_BRIDGE_ENABLE` | 旧串口继电器方案开关（当前主要走声学桥） |
| `DISPLAY_ENABLE` / `VISION_ENABLE` / `TTS_*` | 屏幕/视觉已裁撤，TTS 已移除 |

`main/assets/lang_config.h` 是构建时由 `scripts/gen_lang.py` 生成的，不在仓库里。

## 关键结构

- `atk_dnesp32s3m.cc`：主逻辑（传感器采集、状态机、演示场景、声学桥、MQTT、AI 工具注册）
- `bemfa_alarm.h`：巴法云 MQTT 客户端
- `relay_bridge.h` / `lora_bridge.h`：旧的串口继电器 / LoRa（预留）
- `vision_cam.cc`：ESP32-S3-CAM 视觉（默认关闭）

更详细的符号索引见 [../docs/code-map.md](../docs/code-map.md)，引脚见 [../docs/pins.md](../docs/pins.md)。
