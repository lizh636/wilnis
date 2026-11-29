# 三轴云台固件（gimbal/）

ESP32-S3 + 3 组 42 步进（DM542 驱动）的摄像头云台。支持：

- WiFi + MQTT/HTTP 远程控制（和感知板同一套巴法云主题体系）；
- 断网时自动开热点 `Gimbal-Config`（无密码），手机浏览器访问 `http://192.168.4.1` 配置/点动；
- 串口命令：`wifi add <ssid> <password>`、`move/stop/zero` 等（见源码头部注释）。

## 编译

Arduino IDE 或 arduino-cli（ESP32 core 3.x）：

```bash
arduino-cli core install esp32:esp32
arduino-cli compile --fqbn esp32:esp32:esp32s3 gimbal/gimbal_wifi_v7.ino
```

烧录波特率 115200，**不要**用 QIO/80M（会启动循环）。

## 配置

- `BEMFA_UID`：填你自己的巴法云私钥（占位符）；
- WiFi 用串口 `wifi add` 写入 NVS，不写死在源码里；
- 步进引脚/限位/减速比在源码 `Axis ax[3]` 与 `tiltGain` 处，按你的机械结构调整。

注意：本目录只包含云台固件，不包含相机固件与 3D 打印件。
