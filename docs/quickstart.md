# 快速开始

从零把四个体跑起来。预计 30~60 分钟（大头是 ESP-IDF 组件下载）。

## 0. 准备

| 工具 | 版本 | 用途 |
|---|---|---|
| ESP-IDF | **v6.1** | 感知板固件 |
| Python | 3.9+ | ESP-IDF / 构建脚本 |
| HBuilderX | 最新版 | 编译 uni-app 小程序 |
| 微信开发者工具 | 最新稳定版 | 小程序调试 + 云函数部署 |
| arduino-cli 或 Arduino IDE | ESP32 core 3.x | 云台固件（可选） |

> 第一次编译感知板需要联网下载 `managed_components`（ESP-SR 等，约 700MB），之后可离线。

## 1. 拉代码

```bash
git clone <你的仓库地址> wilnis-opensource
cd wilnis-opensource
```

## 2. 编译 & 烧录感知板

```bash
cd firmware
source ~/esp/esp-idf/export.sh          # 先改 config.h 里的 BEMFA_UID / 主题名
python3 scripts/build.py alientek/atk-dnesp32s3m-wifi --name atk-dnesp32s3m-wifi
```

烧录（**两个 OTA 槽都要刷**，偏移以自己设备分区表为准）：

```bash
cd build
python3 -m esptool --chip esp32s3 --port /dev/cu.usbmodemXXXX --baud 460800 \
  write_flash -z --flash_mode dio --flash_freq 40m --flash_size 16MB \
  0x20000 xiaozhi.bin 0x410000 xiaozhi.bin
```

细节见 [firmware/README.md](../firmware/README.md)。

## 3. 部署云函数

1. 微信开发者工具 → 云开发 → 新建环境，记下环境 ID；
2. 把 `cloudbase/cloudfunctions/` 下 4 个函数分别上传部署（右键「上传并部署：云端安装依赖」）；
3. 在云开发控制台给函数配环境变量（**不要写进代码**）：

| 变量 | 用于 | 说明 |
|---|---|---|
| `BEMFA_UID` | `bemfa` | 巴法云用户私钥 |
| `LLM_BASE_URL` / `LLM_API_KEY` / `LLM_MODEL` | `analyzeCode` | 任意 OpenAI 兼容接口，缺省 DeepSeek |
| `DEVICE_*` | `device` | 见 [cloudbase/README.md](../cloudbase/README.md) |

## 4. 跑小程序

1. HBuilderX 打开 `miniprogram/`；
2. `manifest.json` → 微信小程序 appid 填自己的；
3. `utils/cloud.js` → `CLOUD_ENV` 填云环境 ID；`DEVICE_ENDPOINT` 填 device 函数的 HTTP 访问地址；
4. HBuilderX「运行 → 运行到小程序模拟器 → 微信开发者工具」。

## 5. 云台（可选）

```bash
arduino-cli core install esp32:esp32
arduino-cli compile --fqbn esp32:esp32:esp32s3 gimbal/gimbal_wifi_v7.ino
```

烧录波特率 115200，**不要用 QIO/80M**。配网：串口输入 `wifi add <ssid> <password>`。
细节见 [gimbal/README.md](../gimbal/README.md)。

## 6. 验收

按 [verification.md](verification.md) 逐项过：本地报警、声学桥、小程序控制、演示场景收尾。

## 常见卡点

| 现象 | 原因 |
|---|---|
| 编译报找不到 `lang_config.h` | 正常，构建时由 `scripts/gen_lang.py` 生成 |
| 小程序显示「设备离线」 | 设备没联网 / 云函数 URL 没配 / 巴法云主题不对 |
| 语音命令不动作 | 喇叭音量太小、离线板没被唤醒、或通道被 `silent` 静默操作漏掉（见 acoustic-bridge.md） |
| 云台刷完反复重启 | 用了 QIO/80M 或供电不足 |
