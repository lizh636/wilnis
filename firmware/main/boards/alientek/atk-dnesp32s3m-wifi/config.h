#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>

/* ============ 外设开关：没接的模块直接关掉，省启动时间 ============ */
/* 视觉模块（Hiwonder 摄像头板，I2C）：2026-11-22 起现场没有摄像头，关掉。
   实测关掉前它每次开机要在 I2C 上探测超时 ~7 秒。接回模块改回 1 即可。 */
#define VISION_ENABLE        0
/* 4 路语音继电器桥（GPIO14 → CI-73T2 RXA3）：UART 已按四体隔离物理断开，关掉。 */
/* 4 路继电器语义（2026-11-22 定稿）：
 *   CH1 = 灭火装置      ← 火焰传感器
 *   CH2 = 出水口/排水   ← 积水检测
 *   CH3 = 开窗（舵机）  ← 排风同理：空气差 / 温度高
 *   CH4 = 警报灯        ← 跟随声光报警
 */
#define RELAY_BRIDGE_ENABLE  1

/* ============ 音频：外接 INMP441 麦克风 + MAX98357A 功放（I2S 直连，无编解码器） ============ */
#define AUDIO_INPUT_SAMPLE_RATE  16000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000

/* INMP441 数字麦克风（I2S 输入） */
#define AUDIO_I2S_MIC_GPIO_WS   GPIO_NUM_4    // WS  -> GPIO4
#define AUDIO_I2S_MIC_GPIO_SCK  GPIO_NUM_5    // SCK -> GPIO5
#define AUDIO_I2S_MIC_GPIO_DIN  GPIO_NUM_6    // SD  -> GPIO6

/* MAX98357A 功放（I2S 输出） */
#define AUDIO_I2S_SPK_GPIO_DOUT GPIO_NUM_7    // DIN  -> GPIO7
#define AUDIO_I2S_SPK_GPIO_BCLK GPIO_NUM_15   // BCLK -> GPIO15
#define AUDIO_I2S_SPK_GPIO_LRCK GPIO_NUM_16   // LRC  -> GPIO16

#define BOOT_BUTTON_GPIO GPIO_NUM_0
#define BUILTIN_LED_GPIO GPIO_NUM_41 /* 原 GPIO1 让给 MQ-2 AO */

/* ============ 外接 1.3 寸 OLED (SH1106) 表情屏 ============ */
#define OLED_SDA_PIN   GPIO_NUM_2
#define OLED_SCL_PIN   GPIO_NUM_40
#define OLED_I2C_ADDR  0x3C

/* 板载 0.96 寸 LCD 背光（改用外接 OLED 后关闭它） */
#define DISPLAY_BACKLIGHT_PIN GPIO_NUM_41

/* ==================== 音量按键（外接）==================== */
/*
 * 板上的黑色按钮是 RESET，直接接在芯片 EN 引脚上，程序读不到它
 * （按一下必定硬件重启），所以无法用作音量键。
 * 这里改用外接一个轻触开关：
 *   一端 → GPIO21，另一端 → GND（内部上拉，按下=低电平）
 */
#define VOLUME_BUTTON_GPIO GPIO_NUM_21
#define VOLUME_STEP        10 /* 每按一次的音量步进 */
#define VOLUME_WRAP_MIN    0  /* 超过 100 后回绕到的音量（按需求=最小） */

/* 外接两个 3 针按键模块（VCC/OUT/GND）：绿色=聆听，红色=停止。
 * 模块 OUT 空闲为高，按下为低，所以 Button 用默认 active_low。 */
#define LISTEN_BUTTON_GPIO GPIO_NUM_17
#define STOP_BUTTON_GPIO   GPIO_NUM_18

/* 连续对话窗口：回答完继续听 15 秒，没人说话自动回待机 */
#define LISTENING_FOLLOWUP_MS 15000

/* 外接传感器：火焰传感器（DO/GND/VCC）DO→GPIO8（低电平=检测到火焰）；声光模块 IN→GPIO38 */
#define FLAME_SENSOR_GPIO   GPIO_NUM_8
/* 屏幕开关：0 = 不初始化 OLED（屏幕已裁掉，用框架的 NoDisplay 兜底，不影响其它功能）
   改回 1 即可恢复表情屏 */
#define DISPLAY_ENABLE      0

#define SENSOR_SOUND_GPIO   GPIO_NUM_38
#define SOUND_ACTIVE_HIGH   0   /* 0=低电平响（2026-11-23 实测确认：引脚=0 响、=1 静音） */
#define FLAME_ALARM_PULSE_MS 3000  /* 火焰消失后保持 3 秒，避免抖动 */
#define AIR_QUALITY_GPIO    GPIO_NUM_21 /* 空气质量 DO（原音量键脚，已取消音量键） */
#define RAIN_SENSOR_GPIO    GPIO_NUM_42 /* 雨滴传感器 DO */
#define RAIN_ALARM_ENABLE   0           /* 0=关闭水浸误报警（已有水位传感器）；接好 DO 后改 1 */
#define WATER_LEVEL_ADC_GPIO GPIO_NUM_9  /* 水位 AO → ADC1_CH8 */
/* MH-RD 雨滴/水位感应板：测的是"导电面积/湿润度"，不是真实液位。
   少量积水（约 30% 覆盖）就该报警；等到 80% 全湿才报太晚。
   连续 3 次（SensorTask 100ms 一轮，约 300ms）超阈才算，滤掉 ADC 抖动和偶发水滴。 */
#define WATER_ALARM_PCT     30
#define WATER_CLEAR_PCT     15
#define WATER_CONFIRM_N      3

#define WATER_LEVEL_RAW_DRY 4095        /* 干态 ADC 原始值（实测） */
#define WATER_LEVEL_RAW_WET 862         /* 全浸水 ADC 原始值（实测） */
#define AIR_QUALITY_ADC_GPIO GPIO_NUM_10 /* 空气质量 AO → ADC1_CH9 */
#define AIR_QUALITY_RAW_CLEAN 1755       /* 洁净空气 ADC 原始值（2026-11-26 实测基线；原 710 已漂移，导致正常房间指数 33~37） */
#define AIR_QUALITY_RAW_POLLUTED 3800    /* 污染空气 ADC 原始值（实测峰值） */

/* ---- 自动排风策略（2026-11-25 调整：原来 60 阈值 + 20 秒确认，实际很难触发）---- */
#define AIR_FAN_ON_LEVEL      45      /* 空气质量指数 ≥45 开始计时（基线重标定后，正常房间约 0~10） */
#define AIR_FAN_OFF_LEVEL     25      /* ≤25 才关（滞回，避免抖动） */
#define AIR_FAN_CONFIRM_MS    3000    /* 连续 3 秒打开（原来是 20 秒，太长） */
#define MANUAL_FAN_LOCK_MS    120000  /* 手动操作后 2 分钟内不被自动逻辑覆盖（原 10 分钟） */
#define FAN_GPIO             GPIO_NUM_47 /* 风扇驱动模块 GPIO */
#define LD2410_UART_PORT     0             /* UART0（日志已改到 USB Serial/JTAG） */
#define LD2410_TX_PIN        GPIO_NUM_48   /* ESP32 TX → 雷达 RX（43/44 未引出） */
#define LD2410_RX_PIN        GPIO_NUM_39   /* 雷达 TX → ESP32 RX */
#define LD2410_BAUD          115200

/* DHT11 温湿度（DATA 4.7k 上拉到 3.3V）与 MQ-2 烟雾（AO 分压到 3.3V 内） */
#define DHT11_GPIO           GPIO_NUM_13
#define SMOKE_ADC_GPIO       GPIO_NUM_1
#define SMOKE_ADC_CHANNEL    0
#define SMOKE_ALARM_LEVEL    70   /* 软件 DO：烟雾 ≥70 判超标 */
#define FAN_ACTIVE_LOW       1           /* 1=低电平开（当前模块）；高电平模块改 0 */

/* ============ 功放(MAX98357A)供电开关 —— 关机时彻底断电 ============ */
/*
 * 需求："关机时音频设备不给通电，他就不说话了"
 *
 * 扩展板上用一颗 P-MOS(AO3401, Q3) 做 MAX98357A 的 5V 高边开关，
 * 由本 GPIO 控制通断电：
 *    输出高 = 功放通电，可以发声
 *    输出低 = 功放完全断电，物理上不可能出声（比软件静音可靠）
 *
 * 栅极上有一颗 100K 下拉到 GND，所以上电初期/固件没跑时功放默认断电，
 * 既保证"关机不通电"，也避免上电那一声爆响。
 *
 * 每次放音前固件会自动给功放上电并等待 AMP_POWER_SETTLE_MS 稳定，
 * 不需要你手动管理。
 *
 * ★ 如果你没有用这块扩展板，把下面一行改成 -1 即可完全跳过功放控制，
 *   固件行为与改动前一致（功放常通，关机后仍可能出声）。
 *
 * 注意：这里必须写"纯整数"，不能写 GPIO_NUM_3 —— 因为代码里用 #if 做条件编译，
 * 而预处理器看不懂枚举，会把 GPIO_NUM_3 当成 0，导致功放控制被静默编译掉。
 */
#define AUDIO_AMP_ENABLE_GPIO 3  /* IO3；-1 = 不使用功放开关 */
#define AMP_POWER_SETTLE_MS   20 /* 功放上电后的稳定等待时间(ms) */

/* ==================== 外接 AI 视觉模块（Hiwonder，I2C）==================== */
/*
 * 模块：Hiwonder "ESP32-CAM Carrier Board"（幻尔 ESP32-CAM 载板 / WonderCam 系列），
 *       4 芯线：5V / GND / SDA / SCL，模块自己完成人脸等识别，主控只读结果。
 *
 * 接线（默认：视觉模块独占一条 I2C，见下面 VISION_I2C_SHARE_OLED_BUS）：
 *   5V   → 5V / VIN   （模块要求 5V 供电，接 3.3V 可能识别异常或不启动）
 *   GND  → GND        （必须与 ESP32-S3 共地）
 *   SDA  → GPIO9      （VISION_I2C_SDA_PIN，空闲脚）
 *   SCL  → GPIO10     （VISION_I2C_SCL_PIN，空闲脚）
 *
 * ★★ 上电前必做的一步安全检查 ★★
 *   把模块单独接 5V/GND 上电（先不要把 SDA/SCL 插到板子上），用万用表量
 *   模块 SDA 与 SCL 对 GND 的空闲电压：
 *     ≈ 3.3V  → 可以直接接 ESP32-S3 的 IO，按下面的配置接线；
 *     ≈ 5V    → 模块把 I2C 上拉到了 5V，**绝对不能直连**（S3 的 IO 不耐 5V，
 *               长期接会打坏 IO）。这种情况请加 3.3V↔5V 双向电平转换板，
 *               或者把模块的 I2C 上拉电阻改到 3.3V 一侧。
 *
 * 为什么不和 OLED 共用一条总线（VISION_I2C_SHARE_OLED_BUS 默认 0）：
 *   SH1106 表情屏每 33ms 就整帧重刷 1024 字节，100kHz 下一次刷新要 ≈93ms，
 *   那条总线几乎一直是满的；视觉模块每次读都得排队等完一整帧 OLED 刷新，
 *   追踪会被拖慢、还容易读到超时。独占一条总线就没有这个问题。
 *   如果你确实想省两根线，可以改成 1（这时模块并到 OLED 的 GPIO2/GPIO40 上，
 *   地址不冲突：OLED=0x3C，模块默认=0x52），代价就是上面说的排队。
 */
#define VISION_I2C_SHARE_OLED_BUS 0 /* 0=模块独占 I2C（推荐）；1=与 OLED 共用 */

#if VISION_I2C_SHARE_OLED_BUS
#define VISION_I2C_SDA_PIN OLED_SDA_PIN /* GPIO2  */
#define VISION_I2C_SCL_PIN OLED_SCL_PIN /* GPIO40 */
#else
#define VISION_I2C_PORT    I2C_NUM_1   /* 独立总线用 I2C_NUM_1（I2C_NUM_0 被 OLED 占了） */
#define VISION_I2C_SDA_PIN GPIO_NUM_9  /* 空闲脚；换脚时避开 19/20(USB)、33~37(PSRAM)、45/46(strapping) */
#define VISION_I2C_SCL_PIN GPIO_NUM_10 /* 空闲脚 */
#endif

/* 模块 I2C 地址：驱动会**自动识别**，先试 0x52（ESP32S3-Cam），再试 0x32（WonderCam）。
 * 只有当你把模块地址改过、自动识别不到时，才需要在这里强制指定。 */
#define VISION_I2C_ADDR_ESP32CAM  0x52 /* Hiwonder ESP32S3-Cam：miniArm 套件的摄像头载板 */
#define VISION_I2C_ADDR_WONDERCAM 0x32 /* Hiwonder WonderCam（小幻熊，自带屏幕和拨杆） */
#define VISION_I2C_FORCE_ADDR     0    /* 0 = 自动识别；也可填 0x52 / 0x32 强制指定 */
#define VISION_I2C_FREQ_HZ        100000 /* 两个模块的从机端都是 100kHz */

/* ==================== 人脸追踪（云台自动跟随）==================== */
/*
 * 工作方式：一个低优先级任务以 VISION_TRACK_PERIOD_MS 为周期读模块结果，
 * 用"比例控制 + 死区 + 单周期限幅"驱动 PAN/TILT 两个舵机，把目标框拉到画面中心。
 * 不用完整 PID：人脸框坐标抖动大，微分项会把舵机抖得嗡嗡响。
 *
 * 画面中心不是写死的：驱动会按模块协议给出识别坐标系
 *   ESP32S3-Cam = 240x240（中心 120,120）
 *   WonderCam   = 320x240（中心 160,120）
 *
 * 调参顺序（先小后大）：
 *   1) 先确认方向对不对：让目标在画面左边时头应该向左转。
 *      转反了就改 VISION_PAN_INVERT / VISION_TILT_INVERT。
 *   2) 目标在动但跟不上 → 调大 VISION_KP_DEG_PER_PX（每次加 0.03 左右）；
 *      来回 overshoot 抖 → 调小 Kp 或调小 VISION_MAX_STEP_DEG。
 *   3) 静止时头一直在轻微抽动 → 调大 VISION_DEADBAND_PX。
 */
#define VISION_TRACK_ENABLE_ON_BOOT 1 /* 1=开机自动开始追踪（不喊话也追）；0=要喊“跟着我”才开 */
#define VISION_TRACK_PERIOD_MS      100 /* 追踪周期：100ms = 10Hz，降低 CPU 中断频率，改善卡顿感 */

#define VISION_DEADBAND_PX   22  /* 死区：误差小于它就认为"已经对准了"，不动 */

#define VISION_KP_DEG_PER_PX 0.18f /* 比例系数：误差(px) × Kp = 需要转的角度（原来 0.12，调快） */
#define VISION_MAX_STEP_DEG  8     /* 单周期最大转角，80ms 下约等于 100°/s（原来 6°/100ms） */
#define VISION_SMOOTH_ALPHA  0.5f  /* 误差低通系数(0~1)：越小越平滑越迟钝 */

/*
 * 俯仰增益补偿。
 *
 * 摄像头模块实际按 160x120 采集，再换算到协议的 240x240 空间（两个轴的中心都要落
 * 到 120，所以纵向是 ×2 缩放）。结果是"同一个像素偏移"，纵向报出来的数字是横向的
 * 两倍 —— 不补偿的话俯仰会比水平敏感一倍，容易点头过冲。
 *   模块按 160x120 采集 → 0.5f（默认）
 *   模块按 240x240 采集 → 1.0f
 */
#define VISION_TILT_GAIN_SCALE 0.5f

/* 追踪范围限制（相对各自中位角），防止把线扯断 / 顶到机械限位 */
#define VISION_PAN_RANGE_DEG  65
#define VISION_TILT_RANGE_DEG 30

/* 方向：舵机装反时置 1；TILT 用 VISION_TILT_UP_INCREASES_ANGLE 描述机械方向 */
#define VISION_PAN_INVERT  0
#define VISION_TILT_INVERT 0
/* 1 = 角度变大时摄像头往上抬（目标在画面上方→角度增大）；装反了就改成 0 */
#define VISION_TILT_UP_INCREASES_ANGLE 1

#define VISION_LOST_RECENTER_MS 6000 /* 目标丢失多久后开始"找人"；0=不动，保持原位 */
#define VISION_ACQUIRE_FRAMES   2    /* 连续看到几帧才认为"锁定了目标"（防误触发） */

/* ==================== 自动扫视找人（扩大"能检测到的范围"）==================== */
/*
 * 摄像头视野就那么大（受镜头限制，软件改不了；换广角镜头反而会让脸更小、
 * 检得更近）。所以这里换个思路：**没人脸时让云台自己左右慢慢扫**，
 * 把云台 ±65° 的行程当成"更大的视野"用 —— 你一走进这个扇区就会被它抓到。
 *
 * 工作方式：
 *   连续 VISION_LOST_RECENTER_MS 没看到人脸 → 云台缓慢左右扫视
 *   VISION_SEARCH_RANGE_DEG 度；一扫到脸就立刻恢复追踪。
 */
#define VISION_SEARCH_SWEEP      1  /* 1=没人脸时自动左右扫视找人；0=只回中位（旧行为） */
#define VISION_SEARCH_RANGE_DEG  45 /* 扫视范围：相对中位左右各多少度 */
#define VISION_SEARCH_SPEED_DEG  1  /* 每个追踪周期转多少度（80ms×1°≈12.5°/s，慢一点更容易抓到脸） */
#define VISION_SEARCH_TILT_STEP  1  /* 扫视时俯仰回中位的速度（度/周期） */

/* ==================== 4 路语音继电器模块（CI-73T 四路离线语音模组）============
 *
 * 厂商资料（已确认）：
 *   · 芯片/模组：机芯智能 CI-73T（CI13242 / CI-73T2）
 *   · 串口：**9600 8N1**（厂商 pin_config 里 UART1_TX/RX 都是 9600）
 *   · 帧格式：**AA 55 | msgno | [param...] | 55 AA**
 *       msgno 按"串口输入触发行为"的顺序编号，从 1 开始；
 *       param：整数 4 字节 / 小数 8 字节 / 字符 1 字节，低位在前
 *   · 模组 RX 侧配置里写明了 rx_head="AA 55"、rx_foot="55 AA" —— **它确实收这种帧**
 *   · 默认唤醒词是「你好小宝」；16 条口令（打开/关闭/点动/只开 第一~四路）；
 *     支持自学习改唤醒词和全部口令（说「开始学习唤醒词」/「开始学习」）
 *   · 厂商还提供 PC 工具（ci-tool-kit）可以**自定义固件**：把任意动作分配给
 *     "串口输入触发"，所以理论上能让它按我们定义的 msgno 直接控 4 路继电器
 *
 * 接线（务必按这个来：模块串口多半是 5V 电平，直连会打坏 ESP32 引脚）：
 *   模块 TX ──[10kΩ 串]──┬──→ ESP32 RX (GPIO13)
 *                       └──[20kΩ]── GND
 *   ESP32 TX (GPIO14) ────────→ 模块 RX          （3.3V 直连即可）
 *   模块 GND ──────────────── ESP32 GND          （必须共地）
 *   模块电源：用它自己的 5~24V/>1A 适配器，**不要从模块取电给主板**
 *
 * 协议标定流程：保持 RELAY_UART_ENABLE=1 烧录 → 开机自动从 msgno=1 试到 16 和 0xFF
 * （每 2 秒一个），盯着继电器和它的语音反应，命中的那一行就是答案。
 */
/* 文字转语音（TTS）已从项目移除（2026-11-27）：
 * 现场没有电脑，任何需要 Mac/服务器合成语音的方案都不算数。
 * 设备只能说三类声音：预录 OGG（本地资源）、离线语音板命令词（声学桥）、提示音。
 * 小程序发来的 {"cmd":"speak"} 直接忽略，不再联网。 */

#define RELAY_UART_ENABLE  1
#define RELAY_UART_PORT    1             /* UART1 */
#define RELAY_UART_TX_PIN  GPIO_NUM_14   /* ESP32 TX → 模块 RX */
#define RELAY_UART_RX_PIN  -1            /* 释放 GPIO13 给 DHT11；继电器只发不收 */
#define RELAY_UART_BAUD    9600          /* 厂商资料确认：9600 8N1 */

/* 协议还没标定（下面 8 个帧都是空的）时，开机自动每 2 秒发一个候选帧，
 * 让你**只靠听继电器"咔"的声音**就能找到协议 —— 不需要联网、不需要大模型。
 * 标定完（8 个帧填好）后自动停止试探。 */
#define RELAY_PROBE_ON_BOOT 0

/* 每个候选帧停留多久（毫秒）。2/17、3/17 会自动用 20 秒留给你测语音。
 * 标定时建议 5000（5 秒），一轮约 2 分钟，足够听清哪一路继电器动。 */
#define RELAY_PROBE_DWELL_MS 5000

/* ==================== 串口自环测试（排查"到底是我们还是模块的问题"）============
 *
 * 用法：把模块那两根信号线**拔掉**，用一根杜邦线把 GPIO13 和 GPIO14 **直接短接**，
 *       然后重启。固件会发一帧并检查能不能收到自己 ——
 *         · 日志说「自环测试成功」→ 我们的 UART/代码/引脚全都正常，
 *                                    问题 100% 在模块那一侧（接线方向/电平）
 *         · 日志说「自环测试失败」→ 引脚被板载外设占了，或线/焊点有问题
 * 测完把这行改回 0 即可。
 *
 * ✅ 本机已于 2026-10 做过一次：结果【成功】（收到 AA 55 01 55 AA），
 *    说明主控侧完全正常 —— 之后若串口不通，一律先查模块侧接线/电平。
 */
#define RELAY_UART_LOOPBACK_TEST 0

/* ==================== LoRa 模块（正点原子 ATK-LORA-01，UART2） ==================== */
/*
 * ⚠️ 引脚踩坑记录（重要）：
 * 这块板子的**板载 LCD** 占用了 GPIO11/12/13/38/39/40/41/42
 * （见同系列的 atk-dnesp32s3m-4g/config.h：LCD_CS=39、LCD_MOSI=11、LCD_SCLK=12、
 *   LCD_MISO=13、LCD_RST=38、LCD_DC=40、SPK_EN=42、背光=41）。
 * 我们的固件**没有启用板载 LCD**（用外接 SH1106 OLED，并把背光关掉），所以这些脚
 * 对我们可用 —— 但 39/42 在实物上另有占用，不能用。
 *
 * 接线（模块串口多为 3.3V 逻辑，直连；不确定就先量 TX 空闲电压）：
 *   模块 TXD → ESP32 GPIO11 (RX)
 *   模块 RXD → ESP32 GPIO12 (TX)
 *   模块 MD0 → 3.3V（透传/通信模式，9600）；接 GND 则进 AT/配置模式（115200）
 *   模块 VCC → 5V，GND ↔ GND（共地）
 *   天线必须先装好再上电，否则会烧功放
 *
 * 开机检测：固件会分别用 115200 / 9600 发 "AT\r\n"。
 *   - MD0 接 GND（AT 模式）→ 能收到 OK，显示 "LoRa OK"
 *   - MD0 接 3.3V（透传）→ 单模块收不到 AT 应答，会显示 "LoRa FAIL"
 *     （想单模块自检，把 MD0 临时接 GND；或者给 MD0 接一个 GPIO 并设置 LORA_MD0_GPIO）
 */
#define LORA_UART_ENABLE   1             /* 1=启用 LoRa 串口与开机检测 */
#define LORA_PROBE_ON_BOOT 0             /* 0=开机不探测，避免 lora_probe 一直占着串口锁 */
#define LORA_MD0_GPIO      -1            /* MD0 接 GPIO 时填引脚号；-1=没接（靠手动接 GND/3.3V） */
#define LORA_UART_PORT     2             /* UART2（0=日志口，1=继电器） */
#define LORA_UART_TX_PIN   GPIO_NUM_12   /* ESP32 TX → 模块 RXD */
#define LORA_UART_RX_PIN   GPIO_NUM_11   /* 模块 TXD → ESP32 RX */
/* 按正点原子官方资料：**透传（通信）模式出厂默认 9600 8N1**；AT/配置模式固定 115200 8N1。
 * 这里的值必须和模块当前模式的波特率一致（用 PC 配置软件或 AT+UART 改模块）。 */
#define LORA_UART_BAUD     9600

/* 临时 LoRa 发送压力测试：1=开机自动发 1000 包 TXSTRESS，测完改回 0 重刷 */
#define LORA_TX_STRESS_TEST 0

/* 本机在 LoRa 网络里的节点号（两块板子必须不同！）：
 *   AI 板（小智）      = 1
 *   远端节点（第二块） = 2
 * 帧协议见 lora_protocol.h（两块板子的固件共用同一个头文件） */
#define LORA_NODE_ID       1

/* 标定出协议后，把 4 路的开/关帧填在这里（十六进制，空格分隔，例如 "A0 01 01 A2"）。
 * 留空表示"还没标定"，此时 self.relay.control 会提示你先抓包。 */
#define RELAY_FRAME_CH1_ON  "AA 55 01 55 AA"
#define RELAY_FRAME_CH1_OFF "AA 55 02 55 AA"
#define RELAY_FRAME_CH2_ON  "AA 55 03 55 AA"
#define RELAY_FRAME_CH2_OFF "AA 55 04 55 AA"
#define RELAY_FRAME_CH3_ON  "AA 55 05 55 AA"
#define RELAY_FRAME_CH3_OFF "AA 55 06 55 AA"
#define RELAY_FRAME_CH4_ON  "AA 55 07 55 AA"
#define RELAY_FRAME_CH4_OFF "AA 55 08 55 AA"

/* ==================== 两台"语音助手"的仲裁（AI 板主控 / 开关板兜底）============
 *
 * 目标：
 *   AI 板（小智）有网 → 由它全权控制 4 路继电器，**开关板的离线语音助手要闭嘴**
 *                        （否则两边都响应"威尔尼斯"，会抢控制权）
 *   AI 板断网        → 放开开关板，让它自己的离线语音接管（照样能开灯）
 *
 * 实现方式：AI 板在"网络连上/断开"时，通过串口给开关板发一帧：
 *   RELAY_FRAME_VOICE_OFF —— 网络连上时发（让开关板不要抢控制权）
 *   RELAY_FRAME_VOICE_ON  —— 网络断开时发（放开开关板）
 * 留空 = 不发（还没标定协议时）。
 *
 * ⚠️ 这一帧到底存不存在，取决于开关板的固件：优先找"关闭/开启语音识别"指令；
 *    如果它只有"播报静音"（能不说话但仍会动作），那还得配合下面两条之一：
 *      A) 把开关板的命令词改成**和小智不一样**的（用它自带的学习功能，最省事）
 *      B) 硬件上给它的话筒加一个 MOS 开关，由主板 GPIO 控制通断（彻底但要动板子）
 */
#define RELAY_FRAME_VOICE_OFF ""
#define RELAY_FRAME_VOICE_ON  ""


/* ==================== 巴法云远程报警（小程序 → 巴法云 → 本机） ==================== */
/* 小程序「声光报警」→ 云函数 bemfa 发到 BEMFA_CMD_TOPIC → 本机吸合继电器。
 * BEMFA_UID 是巴法云用户私钥，只用于设备侧，不要外传。 */
#define BEMFA_ALARM_ENABLE   1
#define BEMFA_UID            "YOUR_BEMFA_UID"
#define BEMFA_CMD_TOPIC      "labsensor004alarm"   /* MQTT 主题（类型 1），报警 */
#define BEMFA_CTRL_TOPIC     "labsensor004ctrl"    /* MQTT 主题（类型 1），风扇等控制 */
#define BEMFA_EVENT_TOPIC    "labsensor004event"   /* 报警事件上报，云函数写入 alerts */
#define BEMFA_DATA_TOPIC     "labsensor004data"    /* 空气质量等传感器数据（MQTT 类型 1） */
#define BEMFA_ENV_TOPIC      "labsensor004env"     /* 温湿度/烟雾数据（MQTT 类型 1） */
#define BEMFA_ALARM_CHANNEL  2              /* 用 CH2（config.h 里已标定的那一路） */
#define BEMFA_ALARM_AUTO_OFF_MS 90000       /* 远程点「响」后保持 90 秒或点「停」；
                                               90 秒与兜底保护一致，避免忘了关一直响（原 5 秒太短，演示时像"按两次就关"） */

#endif // _BOARD_CONFIG_H_
