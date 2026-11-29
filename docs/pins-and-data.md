# 威尔尼斯 全部引脚、传感器与数据说明

> 主控：ESP32-S3（正点原子 ATK-DNESP32S3M-WIFI）
> 逻辑电平：3.3V；5V 只给需要 5V 的模块；**所有模块必须共地**。
> 控制台日志已从 UART0 改到 USB Serial/JTAG，UART0 让给 LD2410D。

---

## 零、供电（VCC/GND）总表

| 模块 | VCC | GND | 备注 |
|---|---|---|---|
| 火焰传感器 | **3.3V**（模块可 3.3～5V） | GND | DO 低=有火 |
| 空气质量（MQ 系列） | **5V** | GND | 加热丝需要 5V；AO 若超过 3.3V 必须分压 |
| 水位传感器 | **3.3V**（按模块，可 5V） | GND | AO 进 ADC |
| 水浸/雨滴 | **3.3V** | GND | DO 低=有水 |
| DHT11 | **3.3V** | GND | DATA 4.7k 上拉到 3.3V |
| MQ-2 | **5V** | GND | AO 必须 10k/20k 分压到 GPIO1 |
| LD2410D | **5V** | GND | 模块自带 LDO；UART 3.3V |
| OLED SH1106 | **3.3V** | GND | SDA=2、SCL=40 |
| 风扇 | **5V/12V**（按风扇） | GND | 经驱动模块，控制 GPIO47 |
| 声光报警 | **5V**（按模块） | GND | IN=GPIO38，低触发 |
| 继电器模块 | **5V**（按模块） | GND | TX=GPIO14 |
| LoRa ATK-LORA-01 | **5V** | GND | TXD=11、RXD=12 |
| 功放 MAX98357A | **5V** | GND | EN=GPIO3 |
| 麦克风/喇叭 | 3.3V/5V（按模块） | GND | I2S |

> 所有 GND 必须共地；3.3V 模块不要接 5V。

---

## 一、传感器清单（详细）

### 1. 火焰传感器

| 项目 | 内容 |
|---|---|
| 模块引脚 | VCC、GND、DO |
| ESP32 引脚 | **GPIO8** |
| 信号类型 | 数字量 DO |
| 有效电平 | **低电平 = 检测到火焰** |
| 供电 | 3.3V（模块支持 3.3～5V） |
| 上报 key | `flame`（boolean） |
| 显示 | 有火焰 / 正常 |
| 其他 | 触发报警时声光模块响 3 秒；报警次数存 NVS |

### 2. 空气质量传感器（MQ 系列）

| 项目 | 内容 |
|---|---|
| 模块引脚 | VCC、GND、DO、AO |
| DO | **GPIO21**，低电平=超标 |
| AO | **GPIO10（ADC1_CH9）** |
| 信号类型 | DO 数字量 + AO 模拟量 |
| 供电 | 3.3V |
| 上报 key | `air_quality`（boolean）、`air_level`（0～100） |
| 校准 | 洁净 raw=710 → 0；污染峰值 raw=3800 → 100 |
| 显示 | 空气质量：正常/超标；空气质量指数：0～100 |
| 注意 | 模块需预热；不同 MQ 系列灵敏度不同 |

### 3. 水位传感器

| 项目 | 内容 |
|---|---|
| 模块引脚 | VCC、GND、AO（部分模块还有 DO） |
| AO | **GPIO9（ADC1_CH8）** |
| 信号类型 | 模拟量 |
| 供电 | 3.3V（按模块） |
| 上报 key | `water_level`（0～100，单位 %） |
| 校准 | 干态 raw=4095 → 0%；全浸水 raw=862 → 100% |
| 显示 | 水位：0～100% |
| 注意 | 电极式水位会电解腐蚀，长期用建议换浮球/电容式 |

### 4. 水浸 / 雨滴传感器（DO）

| 项目 | 内容 |
|---|---|
| 模块引脚 | VCC、GND、DO |
| ESP32 引脚 | **GPIO42** |
| 信号类型 | 数字量 |
| 有效电平 | **低电平 = 有水** |
| 供电 | 3.3V |
| 上报 key | `water`（已删除卡片，只用于报警） |
| 行为 | 检测到水触发报警 3 秒；卡片不再显示 |
| 注意 | 已有连续水位后，这个只做“漏水开关量” |

### 5. DHT11 温湿度

| 项目 | 内容 |
|---|---|
| 模块引脚 | VCC、DATA、GND |
| ESP32 引脚 | **GPIO13** |
| 信号类型 | 单总线（1-Wire 自定义时序） |
| 供电 | **3.3V** |
| 上拉 | DATA 到 3.3V 加 **4.7kΩ** |
| 上报 key | `temperature`（°C）、`humidity`（%） |
| 精度 | 温度 ±2°C，湿度 ±5%RH |
| 采样 | 每 2 秒读一次；失败保留上次值 |
| 注意 | 原 GPIO13 是继电器 RX，已释放；继电器只发不收 |

### 6. MQ-2 烟雾/可燃气体

| 项目 | 内容 |
|---|---|
| 模块引脚 | VCC、GND、DO、AO |
| AO | **GPIO1（ADC1_CH0）** |
| DO | 不接（软件阈值代替） |
| 信号类型 | AO 模拟量；DO 数字量 |
| 供电 | **5V**（加热丝约 150mA） |
| 分压 | **AO —10k— GPIO1，GPIO1 —20k— GND**（必须！AO 可能到 5V） |
| 上报 key | `smoke`（0～100）、`smoke_alarm`（boolean） |
| 报警阈值 | **烟雾 ≥70 → smoke_alarm=1** |
| 校准 | 当前按 raw×100/4095；洁净空气实测约 5 |
| 预热 | 首次 3～5 分钟；完全稳定 24 小时 |
| 注意 | DO 只是比较器开关量，浓度必须用 AO |

### 7. LD2410D 24GHz 人体存在雷达

| 项目 | 内容 |
|---|---|
| 模块引脚 | VCC、GND、UART_RX、UART_TX、OUT |
| VCC | **5V**（模块默认已贴 LDO） |
| GND | GND |
| 模块 TX | **GPIO39**（ESP32 RX） |
| 模块 RX | **GPIO48**（ESP32 TX） |
| OUT | 不接 |
| 串口 | **115200 8N1** |
| 输出格式 | 无人：`OFF`；有人：`distance: XX`（cm） |
| 上报 key | `presence`（boolean）、`distance`（cm） |
| 测距 | 0～约 600cm，实际 10m 内；有波动 |
| 注意 | GPIO43/44 未引出，UART0 走 GPIO48/39；控制台改 USB |

---

## 二、执行器

### 8. 风扇/排风

| 项目 | 内容 |
|---|---|
| ESP32 引脚 | **GPIO47** |
| 驱动 | 风扇驱动模块（MOSFET/继电器） |
| 有效电平 | **低电平 = 开**，高电平 = 关 |
| 控制来源 | 小程序「排风」开关、语音、自动排风 |
| 自动逻辑 | 空气指数 ≥60 持续 20 秒自动开；≤40 自动关；手动后 10 分钟不自动干预 |
| 隐藏状态 | `fan_on` 回传，开关同步，不显示卡片 |

### 9. 声光报警模块

| 项目 | 内容 |
|---|---|
| ESP32 引脚 | **GPIO38** |
| 有效电平 | **低电平 = 响/亮** |
| 触发 | 火焰、空气质量、水浸、远程报警、手动 |
| 时长 | 火焰/空气/水浸 3 秒；远程 5 秒；语音手动 60 秒 |
| 次数 | 存 NVS `alarm`/`count` |

---

## 三、显示、音频、按键

| 模块 | 引脚 | ESP32 | 说明 |
|---|---|---|---|
| OLED SH1106 | SDA | **GPIO2** | I2C 地址 0x3C |
| OLED | SCL | **GPIO40** | — |
| 板载 LED | — | **GPIO41** | 原 GPIO1 让给 MQ-2 |
| 麦克风 I2S | WS / SCK / SD | GPIO4 / GPIO5 / GPIO6 | — |
| 喇叭 I2S | DIN / BCLK / LRCK | GPIO7 / GPIO15 / GPIO16 | MAX98357A |
| 功放供电开关 | EN | **GPIO3** | 高=通电 |
| LISTEN 键 | — | GPIO17 | 按下低 |
| STOP 键 | — | GPIO18 | 按下低 |
| BOOT | — | GPIO0 | 启动模式 |

---

## 四、通信模块

| 模块 | 引脚 | ESP32 | 参数 |
|---|---|---|---|
| LoRa ATK-LORA-01 | TXD（模块发） | **GPIO11**（ESP RX） | 9600 8N1 |
| LoRa | RXD（模块收） | **GPIO12**（ESP TX） | 9600 8N1 |
| LoRa | MD0 | 3.3V | 透传模式 |
| LoRa | AUX | 不接 | — |
| 继电器模块 | RX（模块收） | **GPIO14**（ESP TX） | 9600 8N1 |
| 继电器模块 | TX | 不接 | 原 GPIO13 让给 DHT11 |
| USB | D-/D+ | GPIO19/20 | 原生 USB Serial/JTAG |

---

## 五、GPIO 占用总表

| GPIO | 用途 | 方向/类型 |
|---|---|---|
| 0 | BOOT 按键 | 输入 |
| 1 | MQ-2 AO | ADC1_CH0 |
| 2 | OLED SDA | I2C |
| 3 | 功放供电 EN | 输出 |
| 4 | 麦克风 WS | I2S |
| 5 | 麦克风 SCK | I2S |
| 6 | 麦克风 SD | I2S |
| 7 | 喇叭 DIN | I2S |
| 8 | 火焰 DO | 输入 |
| 9 | 水位 AO | ADC1_CH8 |
| 10 | 空气质量 AO | ADC1_CH9 |
| 11 | LoRa TXD → ESP RX | UART2 RX |
| 12 | ESP TX → LoRa RXD | UART2 TX |
| 13 | DHT11 DATA | 单总线 |
| 14 | 继电器 TX | UART1 TX |
| 15 | 喇叭 BCLK | I2S |
| 16 | 喇叭 LRCK | I2S |
| 17 | LISTEN 键 | 输入 |
| 18 | STOP 键 | 输入 |
| 19/20 | USB D-/D+ | USB |
| 21 | 空气质量 DO | 输入（音量键已取消） |
| 33～37 | PSRAM | 不可用 |
| 38 | 声光报警 | 输出 |
| 39 | LD2410D TX → ESP RX | UART0 RX |
| 40 | OLED SCL | I2C |
| 41 | 板载 LED / 原背光 | 输出 |
| 42 | 水浸 DO | 输入 |
| 43/44 | 未引出 | — |
| 45/46 | Strapping，避免使用 | — |
| 47 | 风扇控制 | 输出（低开） |
| 48 | ESP TX → LD2410D RX | UART0 TX |

---

## 六、ADC 通道与校准

| 功能 | GPIO | ADC1 通道 | 校准 |
|---|---|---|---|
| MQ-2 烟雾 | GPIO1 | CH0 | raw×100/4095；阈值 70 |
| 水位 | GPIO9 | CH8 | 干 4095→0%，湿 862→100% |
| 空气质量 | GPIO10 | CH9 | 洁净 710→0，污染 3800→100 |

ADC 衰减：12dB（约 0～3.1V 量程）。**任何超过 3.3V 的模拟信号必须先分压。**

---

## 七、云端数据格式

### 主数据主题 `labsensor004data`

```json
{
  "flame": false,
  "air_quality": false,
  "water_level": 0,
  "air_level": 0,
  "presence": true,
  "distance": 58,
  "fan_on": false
}
```

### 环境主题 `labsensor004env`

```json
{ "t": 25, "h": 44, "s": 5, "a": 0 }
```

- `t` 温度 °C
- `h` 湿度 %
- `s` 烟雾 0～100
- `a` 烟雾报警 0/1（≥70）

### 云函数写入的传感器 key

| key | 标签 | 单位 | 类型 |
|---|---|---|---|
| flame | 火焰 | — | boolean |
| air_quality | 空气质量 | — | boolean |
| air_level | 空气质量指数 | — | number |
| water_level | 水位 | % | number |
| presence | 人体存在 | — | boolean |
| distance | 人体距离 | cm | number |
| temperature | 温度 | °C | number |
| humidity | 湿度 | % | number |
| smoke | 烟雾 | — | number |
| smoke_alarm | 烟雾报警 | — | boolean |
| fan_on | 风扇（隐藏字段） | — | boolean |

### 控制主题

| 主题 | 方向 | 用途 |
|---|---|---|
| `labsensor004alarm` | 云→设备 | 声光报警开/关 |
| `labsensor004ctrl` | 云→设备 | 风扇开/关 |
| `labsensor004event` | 设备→云 | 报警事件（次数/来源） |

---

## 八、接线注意事项

1. **MQ-2 AO 必须分压**：AO—10k—GPIO1，GPIO1—20k—GND；DO 不接；
2. **DHT11 DATA 必须 4.7k 上拉**到 3.3V；
3. **LD2410D 5V 供电、3.3V UART**，TX/RX 交叉；
4. 所有模块 **GND 共地**；
5. 风扇是 **低电平触发**；
6. GPIO43/44 没引出，不要按默认 UART0 引脚接；
7. GPIO1 已给 MQ-2，板载 LED 改到 GPIO41；
8. GPIO13 已给 DHT11，继电器 RX 不再使用；
9. 45/46 是 strapping 脚，尽量别用；
10. OLED 黑屏先查 SDA=GPIO2、SCL=GPIO40、供电和共地。

---

## 九、当前已知问题

| 问题 | 状态/原因 |
|---|---|
| OLED 黑屏 | I2C 0x3C 无应答，硬件接线/供电问题 |
| LoRa 接上后屏幕不亮 | 供电/接线干扰，与固件无关 |
| MQ-2 洁净空气原为 90 | 之前接的是 DO；改 AO+分压后正常（约 5） |
| 雷达距离跳动 | 正常测距波动，已降频上报 |
| 屏幕不显示但数据正常 | 不影响云端和小程序 |
