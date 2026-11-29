# 03 · 关键常量（引脚 / 阈值 / 主题 / 通道）

> 全部来自感知板 `config.h`。改硬件或调参**只改这里**，不要在 `.cc` 里写魔法数字。

---

## 一、感知板引脚表

| 用途 | 宏 | GPIO | 备注 |
|---|---|---|---|
| 麦克风 WS | `AUDIO_I2S_MIC_GPIO_WS` | 4 | |
| 麦克风 SCK | `AUDIO_I2S_MIC_GPIO_SCK` | 5 | |
| 麦克风 DIN | `AUDIO_I2S_MIC_GPIO_DIN` | 6 | |
| 喇叭 DOUT | `AUDIO_I2S_SPK_GPIO_DOUT` | 7 | |
| 喇叭 BCLK | `AUDIO_I2S_SPK_GPIO_BCLK` | 15 | |
| 喇叭 LRCK | `AUDIO_I2S_SPK_GPIO_LRCK` | 16 | |
| 功放开关 | `AUDIO_AMP_ENABLE_GPIO` | 3 | 高=通电；-1=不用 |
| BOOT 键 | `BOOT_BUTTON_GPIO` | 0 | 长按配网 |
| 板载 LED | `BUILTIN_LED_GPIO` | 41 | |
| 停止键 | `STOP_BUTTON_GPIO` | 18 | |
| 聆听键 | `LISTEN_BUTTON_GPIO` | 17 | |
| 火焰（DO） | `FLAME_SENSOR_GPIO` | 8 | **低=有火**，已上拉；开机 3 秒宽限 |
| 声光模块 | `SENSOR_SOUND_GPIO` | 38 | **低=响**（`SOUND_ACTIVE_HIGH 0`） |
| 空气 DO | `AIR_QUALITY_GPIO` | 21 | 数字量阈值 |
| 空气 AO | `AIR_QUALITY_ADC_GPIO` | 10 | ADC1_CH9 |
| 水位 AO | `WATER_LEVEL_ADC_GPIO` | 9 | ADC1_CH8 |
| 烟雾 AO | `SMOKE_ADC_GPIO` | 1 | ADC1_CH0 |
| DHT11 | `DHT11_GPIO` | 13 | |
| 排风 | `FAN_GPIO` | 47 | `FAN_ACTIVE_LOW 1` → 低=开 |
| 雷达 TX | `LD2410_TX_PIN` | 48 | ESP32→雷达 |
| 雷达 RX | `LD2410_RX_PIN` | 39 | 雷达→ESP32 |
| 继电器串口 TX | `RELAY_UART_TX_PIN` | 14 | UART1 9600（**旧方案**） |
| LoRa TX/RX | `LORA_UART_TX_PIN` / `RX` | 12 / 11 | UART2，预留（开机不探测） |
| 雨滴 DO | `RAIN_SENSOR_GPIO` | 42 | 低=有水；`RAIN_ALARM_ENABLE=0` 暂关闭 |
| OLED SDA / SCL | `OLED_SDA_PIN` / `OLED_SCL_PIN` | 2 / 40 | `DISPLAY_ENABLE=0`，屏幕已裁 |
| 视觉 I2C | `VISION_I2C_SDA_PIN` / `SCL` | 2 / 40 | `VISION_ENABLE=0`；若启用要避开 9/10（已被水位/空气 ADC 占） |

> ⚠️ **别碰的脚**：19/20（USB）、33~37（PSRAM）、26~32（Flash）、45/46（strapping）、43/44（USB 日志，未引出）。
> 已用/预留总集：0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,21,38,39,40,41,42,47,48。
> 两个宏重脚但**当前不冲突**：GPIO41 = 板载 LED + OLED 背光（屏已裁）；GPIO21 = 空气 DO + 已取消的音量键。

## 二、阈值（调参改这里）

| 参数 | 宏 | 值 | 说明 |
|---|---|---|---|
| 水位报警 | `WATER_ALARM_PCT` | 30 | ≥30% 触发 |
| 水位解除 | `WATER_CLEAR_PCT` | 15 | ≤15% 才解除（滞回） |
| 水位去抖 | `WATER_CONFIRM_N` | 3 | 连续 3 次才认 |
| 水位 ADC 干 | `WATER_LEVEL_RAW_DRY` | 4095 | 实测 |
| 水位 ADC 湿 | `WATER_LEVEL_RAW_WET` | 862 | 全浸水实测 |
| 空气 ADC 洁净 | `AIR_QUALITY_RAW_CLEAN` | **1755** | 2026-11-26 重标定（原 710 已漂移 → 正常房间指数 33~37，风扇常开） |
| 空气 ADC 污染 | `AIR_QUALITY_RAW_POLLUTED` | 3800 | 实测峰值 |
| **自动排风开** | `AIR_FAN_ON_LEVEL` | **45** | ≥45 开始计时（重标定后正常房间 11~17） |
| **自动排风关** | `AIR_FAN_OFF_LEVEL` | **25** | 滞回 |
| **排风确认时间** | `AIR_FAN_CONFIRM_MS` | **3000** | 连续 3 秒（原 20 秒） |
| 手动锁定期 | `MANUAL_FAN_LOCK_MS` | 120000 | 2 分钟不自动干预 |
| 烟雾超标 | `SMOKE_ALARM_LEVEL` | 70 | 软件 DO |
| 火焰保持 | `FLAME_ALARM_PULSE_MS` | 3000 | 火灭后保持 3 秒 |

## 三、功能开关（编译期）

| 开关 | 值 | 含义 |
|---|---|---|
| `DISPLAY_ENABLE` | **0** | 屏幕已裁（0=不初始化 OLED） |
| `VISION_ENABLE` | **0** | 视觉模块已裁 |
| `RELAY_BRIDGE_ENABLE` | 1 | 继电器串口桥（现主要走声学桥，串口可留） |
| `RELAY_UART_ENABLE` | 1 | UART1 发帧 |
| `LORA_UART_ENABLE` | 1 | LoRa 串口（探测关闭） |
| `LORA_PROBE_ON_BOOT` | 0 | 开机不探测 |
| `SOUND_ACTIVE_HIGH` | **0** | 声光低电平响（实测确认） |
| `FAN_ACTIVE_LOW` | 1 | 排风低电平开 |
| `BEMFA_ALARM_ENABLE` | 1 | 启用巴法云 |
| `RAIN_ALARM_ENABLE` | 0 | 雨滴传感器暂不用 |

## 四、巴法云 MQTT

| 项 | 值 |
|---|---|
| UID | `YOUR_BEMFA_UID` |
| 主题前缀 | `labsensor004` |
| `...ctrl` | 控制下发（`{"cmd":"fan","value":"on"}`） |
| `...data` | 传感器 JSON |
| `...env` | 温湿度/烟雾 |
| `...event` | 报警事件（→ 云数据库 alerts） |
| `...alarm` | 报警通道 |
| 端口 | 9501（MQTT over TCP） |

## 五、四路继电器语义（2026-11-25 重定义）

| 通道 | 名称 | 离线板引脚 | 触发 |
|---|---|---|---|
| CH1 | 风扇（第二风扇） | GPIO_A6 | 空气差/烟雾 → 与感知板风扇同时转 |
| CH2 | 灭火装置 | GPIO_A5 | 火焰 |
| CH3 | 排水（演示） | GPIO_A0 | 积水 |
| CH4 | 指示灯 | GPIO_C1 | 跟随声光报警开关：**声光报警响/停都会播「打开/关闭第四路」**（离线板灯只能靠声学桥点亮，2026-11-27 定稿）；手动「打开/关闭第四路」同样播 |

`ChannelName()` 在 `atk_dnesp32s3m.cc:525`。

## 六、离线板唤醒/命令词

```text
唤醒词：小宝        （唤醒灵敏度=高，识别灵敏度=高）
命令词：打开第一路 / 关闭第一路
       打开第二路 / 关闭第二路
       打开第三路 / 关闭第三路
       打开第四路 / 关闭第四路
       全部关闭            ← 四路同时断开
回复语：好的 / 我在 / 你说 / 有什么可以帮到你
```

## 七、云台参数

| 项 | 值 |
|---|---|
| 轴1 偏航 | PUL 4 / DIR 5 / 80 步/度 |
| 轴2 俯仰左 | PUL 17 / DIR 18 / 71.11 步/度 |
| 轴3 俯仰右 | PUL 10 / DIR 11 / 71.11 步/度 |
| 差动比 | `tiltGain = 1.9952`（摄像头角/电机角） |
| 俯仰软限位 | ±90°（点动留 2° 余量） |
| 偏航 | 不限位（但单次点动 15 秒上限） |
| 热点 | `Gimbal-Config`（开放，无密码）→ `http://192.168.4.1` |
| MQTT | 同巴法云，主题 `labsensor004ctrl` |

## 八、小程序 / 云环境

| 项 | 值 |
|---|---|
| appid | `YOUR_MINIPROGRAM_APPID` |
| 云环境 | `YOUR_CLOUD_ENV_ID` |
| 云函数 | `bemfa` / `device` / `system` / `analyzeCode` |

## 九、音量链路（2026-11-27 实测，排查"声音小"先看这里）

| 层次 | 说明 |
|---|---|
| App / MQTT | `volume` 0~100，写 NVS 持久化；小程序滑块同范围 |
| 固件数字增益 | `NoAudioCodec::Write`：`volume_factor = (vol/100)^2 × 65536`，**100 = 65536 = 1.0 倍（满量程，没有数字余量）** |
| 预录语音素材 | 实测峰值 ≈ **-3.1 ~ -3.6 dBFS**（auto_normal / demo），素材本身不小声 |
| 功放 | MAX98357A，增益由模块 **GAIN 脚**决定：接 VDD=15dB / 悬空=9dB / 接 GND=3dB（接 GND 时最安静） |
| 供电 | 5V 经 P-MOS(Q3) 高边开关，`AUDIO_AMP_ENABLE_GPIO=3` 高电平才通电 |
| 喇叭 | 阻抗越低越响（4Ω 比 8Ω 响一倍），额定功率要 ≥3W |

**结论**：软件拉到 100 就到顶了，再放大必然削波失真；还想更响只能动硬件 —— 先把 MAX98357A 的 GAIN 脚改到 VDD（+6dB 起），再查 5V 压降和喇叭阻抗。
