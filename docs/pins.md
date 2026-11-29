# 威尔尼斯 传感器/模块引脚汇总

> 主控：ESP32-S3（ATK-DNESP32S3M-WIFI）
> 所有模块必须与主控**共地**；3.3V 逻辑，5V 只给需要 5V 的模块。

## 一、传感器引脚

| 传感器 | 模块引脚 | ESP32 引脚 | 说明 |
|---|---|---|---|
| 火焰传感器 | DO | **GPIO8** | 低电平=检测到火焰 |
| 火焰传感器 | VCC / GND | 3.3V（或 5V，按模块）/ GND | — |
| 空气质量 | DO | **GPIO21** | 低电平=超标 |
| 空气质量 | AO | **GPIO10**（ADC1_CH9） | 0～100 指数，已校准 |
| 水位 | AO | **GPIO9**（ADC1_CH8） | 0～100%，干=4095、湿=862 |
| 水浸/雨滴 | DO | **GPIO42** | 低电平=有水；只用于报警，不显示卡片 |
| DHT11 温湿度 | DATA | **GPIO13** | 单总线；DATA 到 3.3V 加 **4.7k 上拉** |
| DHT11 | VCC / GND | 3.3V / GND | — |
| MQ-2 烟雾 | AO | **GPIO1**（ADC1_CH0） | **必须分压**：AO—10k—GPIO1，GPIO1—20k—GND |
| MQ-2 | VCC / GND | **5V** / GND | 加热丝约 150mA；预热 3～5 分钟 |
| LD2410D 雷达 | TX | **GPIO39**（ESP32 RX） | 模块发 → 主控收 |
| LD2410D | RX | **GPIO48**（ESP32 TX） | 主控发 → 模块收 |
| LD2410D | VCC / GND | **5V** / GND | 模块默认已贴 LDO |
| LD2410D | OUT | 不接 | 用 UART 读 `OFF` / `distance: XX`，115200 8N1 |

## 二、执行器/显示/通信

| 模块 | 引脚 | ESP32 | 说明 |
|---|---|---|---|
| 风扇 | 控制 | **GPIO47** | **低电平开**，高电平关 |
| 声光报警 | IN | **GPIO38** | 低电平响/亮 |
| OLED（SH1106） | SDA | **GPIO2** | I2C 地址 0x3C |
| OLED | SCL | **GPIO40** | — |
| 继电器模块 | TX | **GPIO14** | UART1，9600 8N1，只发不收 |
| 继电器模块 | RX | 不接 | 原 GPIO13 已让给 DHT11 |
| LoRa（ATK-LORA-01） | TXD | **GPIO11** | UART2，9600 8N1 |
| LoRa | RXD | **GPIO12** | — |
| LoRa | MD0 | 3.3V | 透传模式 |
| 功放 MAX98357A | 供电开关 | **GPIO3**（纯整数 3） | 高=通电 |
| 麦克风 I2S | WS/SCK/SD | GPIO4 / GPIO5 / GPIO6 | — |
| 喇叭 I2S | DIN/BCLK/LRCK | GPIO7 / GPIO15 / GPIO16 | — |
| 板载 LED | — | **GPIO41** | 原 GPIO1 让给 MQ-2 AO；GPIO41 也是原 LCD 背光脚 |
| 按键 | LISTEN / STOP | GPIO17 / GPIO18 | — |
| BOOT | — | GPIO0 | 启动模式 |

## 三、ADC 通道对照

| 功能 | GPIO | ADC1 通道 |
|---|---|---|
| MQ-2 烟雾 AO | GPIO1 | CH0 |
| 水位 AO | GPIO9 | CH8 |
| 空气质量 AO | GPIO10 | CH9 |

## 四、注意事项

1. **MQ-2 AO 必须分压**，AO 可能到 5V，直接进 GPIO1 会损坏芯片；
2. **DHT11 DATA 必须 4.7k 上拉到 3.3V**；
3. LD2410D 用 **5V 供电、3.3V UART**，TX/RX 交叉接；
4. GPIO43/44 未引出，雷达 UART0 改用 GPIO48/39；
5. 所有模块 GND 必须共地；
6. 风扇是低电平触发；
7. GPIO21 同时是空气质量 DO 和原音量键，音量键已取消。
