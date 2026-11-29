#include "wifi_board.h"
#include "codecs/no_audio_codec.h"
#include "display/sh1106_faces_display.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "led/single_led.h"
#include "vision_cam.h"
#include "relay_bridge.h"
#include "bemfa_alarm.h"
#include "lora_bridge.h"
#include "mcp_server.h"
#include "board.h"
#include "ssid_manager.h"
#include "settings.h"
#include "driver/gpio.h"
#include "assets/lang_config.h"

#include <driver/uart.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_rom_sys.h>
#include <driver/i2c_master.h>

#include <cstdio>
#include <functional>
#include <utility>

#define TAG "atk_dnesp32s3m_wifi"

/* 关机流程：先说完 "Goodbye..." 再关闭唤醒词与麦克风，所以用一次性定时器延后。
 * 取值略长于 power_off_goodbye.ogg 的时长（约 3.8s）。 */
#define POWER_OFF_FINALIZE_DELAY_MS 4200

/*
 * 让 MAX98357A 的 5V 高边开关（P-MOS）跟着"放音"自动通断。
 *
 * 为什么需要它：config.h 里承诺"每次放音前固件会自动给功放上电"，但原实现只在
 * 软开机路径里调用了 AmpPowerOn() —— 于是**冷启动后功放一直是断电的**，整机静音
 * （包括开机问候语、联网播报、甚至云端说话都听不到）。
 *
 * AudioService 每次开始/结束放音都会调用 AudioCodec::EnableOutput()，正好是补这个
 * 逻辑的位置：上电时等 AMP_POWER_SETTLE_MS 稳定（避免吃掉第一个字），不发声时断电
 * （物理上不可能出声，也省电）。
 */
class AmpGatedCodec : public NoAudioCodecSimplex {
public:
    using NoAudioCodecSimplex::NoAudioCodecSimplex;

    void SetAmpGate(std::function<void(bool)> gate) { amp_gate_ = std::move(gate); }

    void EnableOutput(bool enable) override {
        if (amp_gate_ && enable != amp_gate_state_) {
            amp_gate_state_ = enable;
            amp_gate_(enable); /* true=功放上电(含稳定等待)，false=功放断电 */
        }
        NoAudioCodecSimplex::EnableOutput(enable);
    }

private:
    std::function<void(bool)> amp_gate_;
    bool amp_gate_state_ = false;
};

class atk_dnesp32s3m_wifi : public WifiBoard {
private:
    Button boot_button_;
    Button listen_button_;
    Button stop_button_;
    Sh1106FacesDisplay* display_ = nullptr;

    /* 转头舵机（水平 PAN）：黄线=GPIO17 信号。构造函数只保存引脚，Init() 里才真正初始化。 */

    esp_timer_handle_t power_off_timer_ = nullptr;
    bool powered_off_ = false;
    bool muted_ = false;
    bool boot_relay_test_on_ = false; /* 无麦克风测试模式：BOOT 单击开/关第二路 */
    uint32_t boot_toggle_generation_ = 0;
    bool amp_powered_ = false;   // 功放当前是否通电（仅当 AUDIO_AMP_ENABLE_GPIO >= 0 有意义）

    /* 外接 AI 视觉模块（Hiwonder，I2C）+ 人脸追踪 */
    i2c_master_bus_handle_t vision_bus_ = nullptr;
    VisionCam* vision_cam_ = nullptr;

    /* 4 路语音继电器模块的串口桥（抓包/试发/控制） */
    RelayBridge relay_bridge_;

    /* 巴法云远程报警：订阅控制主题，吸合继电器 */
    BemfaAlarm bemfa_alarm_;

    /* 正点原子 LoRa（ATK-LORA-01，透传模式）串口桥 */
    LoraBridge lora_bridge_;

    /* 火焰传感器（GPIO8，低电平=有火焰）；空气质量（GPIO21，低电平=超标） */
    volatile bool flame_detected_ = false;
    int flame_hits_ = 0;                  /* 火焰 DO 连续低电平次数（300ms 去抖） */
    volatile bool air_bad_ = false;
    volatile bool rain_detected_ = false;
    volatile bool water_high_ = false;      /* 检测到积水 */
    bool relay_ch_state_[4] = {false, false, false, false};  /* 1灭火 2排水 3开窗 4警报灯 */
    /* 2026-11-27：唤醒词播完到命令词之间要等 3.3 秒，这期间状态可能被传感器/手动指令改掉。
       原来直接丢弃命令词，喇叭里就只剩半句「你好小宝」；现在改成补播当前状态的命令词，
       并记录"刚播过什么"，避免重试任务再播一遍。 */
    int64_t last_cmd_spoken_ms_[4] = {0, 0, 0, 0};
    bool    last_cmd_spoken_on_[4] = {false, false, false, false};
    volatile bool voice_cmd_busy_ = false;
    /* 语音仲裁：同一时刻只允许一条语音（或一组连续指令）在播，来晚的直接丢弃，
       否则状态语音、声学指令、演示语音会互相插队，听起来就是"乱"。 */
    volatile int64_t voice_busy_until_ms_ = 0;
    std::string      last_status_clip_;
    int64_t          last_status_at_ms_ = 0;

    struct VoicePair {
        atk_dnesp32s3m_wifi* self;
        std::string wake;
        std::string cmd;
    };

    struct DeferredVoice {
        atk_dnesp32s3m_wifi* self;
        std::string clip;
    };
    int water_hits_ = 0;                    /* 连续超阈次数（去抖） */
    volatile bool water_sensor_ok_ = true;  /* 水位传感器读数是否合理（raw 不能接近 0） */
    int64_t boot_at_ms_ = 0;
    int64_t last_ch3_voice_ms_ = 0;
    volatile bool sound_selftest_running_ = false;   /* 开窗语音限频：60 秒最多播一次 */                /* 上电时刻（开机 6 秒内不播报，避免一上电就乱叫） */
    int auto_last_mode_ = -1;               /* 状态机上次的 mode（演示模式会重置它） */
    int demo_mode_ = -1;                    /* 正在演示的场景编号，-1=没在演示 */
    static constexpr int kDemoDurationMs = 12000;   /* 演示窗口：12 秒（调大=收尾「全部关闭」说得更晚） */
    volatile int demo_seq_ = 0;             /* 演示序号：连点按钮时旧任务靠它作废 */
    int64_t demo_until_ms_ = 0;             /* 演示到期时间 */
    /* 2026-11-27：静默置关只改本板账本，离线板物理通道不会自己关。
       这里记录"本板已置关、但离线板可能还在开"的通道位，收尾/兜底时补发关闭命令。 */
    int carried_close_mask_ = 0;

    volatile bool radar_present_ = false;
    volatile int radar_distance_cm_ = 0;
    adc_oneshot_unit_handle_t water_adc_ = nullptr;
    int water_level_ = 0;                 /* 0~100% */
    int water_raw_ = 0;                   /* ADC 原始值，便于现场校准 */
    int last_water_pct_ = -1;
    int air_level_ = 0;                   /* 空气质量指数 0~100 */
    int air_raw_ = 0;
    int last_air_level_ = -1;
    volatile bool dht_ok_ = false;       /* DHT11 至少成功读到一次（避免上电先报 0℃/0%） */
    int dht_temp_ = 0;
    int dht_hum_ = 0;
    int smoke_level_ = 0;
    int64_t radar_off_since_ms_ = 0;      /* 雷达首次报 OFF 的时间（30 秒去抖用） */
    int64_t last_radar_pub_ms_ = 0;
    int last_radar_pub_cm_ = -1;
    int64_t air_high_since_ms_ = 0;        /* 空气质量超 60 起始时间 */
    int64_t manual_fan_until_ms_ = 0;      /* 手动控制后的自动排风屏蔽期 */
    bool fan_on_ = false;
    bool alarm_on_ = false;
    volatile bool voice_all_running_ = false;  /* 预录语音连播中 */
    int alarm_count_ = 0;                 /* 累计报警次数（重启清零） */
    int64_t alarm_hold_until_ms_ = 0;     /* 报警保持到什么时候（毫秒） */
    int64_t alarm_started_ms_ = 0;        /* 这次报警开始的时刻（90 秒兜底用） */

    /* 传感器上报节流：200ms 采样的 ADC 抖动不必每条都发 MQTT（原来 60 秒发了 179 条） */
    static constexpr int64_t kSensorPubMinIntervalMs = 1000;
    int64_t last_pub_send_ms_ = 0;
    bool pub_pending_ = false;            /* 被节流挡下的上报，稍后补发 */
    int air_raw_smooth_ = -1;             /* 空气质量 ADC 一阶低通后的原始值 */

    /* 联网播报的最小间隔：网络抖动时避免反复播报（毫秒） */
    static constexpr int64_t kAnnounceMinIntervalMs = 10000;
    int64_t last_announce_ms_ = -100000;

    /* Application 在启动时注册的网络事件回调（WifiBoard 只有一个回调槽，
     * 我们把它链在自己的播报后面，见 SetNetworkEventCallback 的 override） */
    NetworkEventCallback app_network_callback_;

    // 用外接 SH1106 OLED 表情屏替代板载 LCD
    void InitializeSh1106Display() {
#if !DISPLAY_ENABLE
        ESP_LOGW(TAG, "屏幕已裁掉（DISPLAY_ENABLE=0）：不初始化 OLED，改用无屏兜底");
        display_ = nullptr;
        return;
#endif
        // 关闭板载 0.96 寸 LCD 背光（GPIO41 输出低 = 灭）
        gpio_config_t bl = {
            .pin_bit_mask = 1ULL << DISPLAY_BACKLIGHT_PIN,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&bl);
        gpio_set_level(DISPLAY_BACKLIGHT_PIN, 0);

        // OLED 走 I2C_NUM_0（没有 ES8388 后这条总线空闲）
        display_ = new Sh1106FacesDisplay(OLED_SDA_PIN, OLED_SCL_PIN, OLED_I2C_ADDR, I2C_NUM_0);
    }

    /* ==================== 功放供电开关（可选）====================
     * 扩展板上用 P-MOS(Q3) 开关 MAX98357A 的 5V：
     *   IO3 高电平 = 功放通电可发声；低电平 = 功放彻底断电，物理上不可能出声。
     * 若未使用该扩展板，在 config.h 里把 AUDIO_AMP_ENABLE_GPIO 设为 -1 即可跳过。 */
    void InitializeAmpPower() {
#if AUDIO_AMP_ENABLE_GPIO >= 0
        const gpio_num_t amp_gpio = static_cast<gpio_num_t>(AUDIO_AMP_ENABLE_GPIO);
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << AUDIO_AMP_ENABLE_GPIO,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&cfg);
        // 上电先保持断电：避免固件起来之前的那一声爆响
        gpio_set_level(amp_gpio, 0);
        amp_powered_ = false;
        ESP_LOGI(TAG, "功放供电开关已就绪，GPIO%d（初始=断电）", AUDIO_AMP_ENABLE_GPIO);
#else
        ESP_LOGI(TAG, "未配置功放供电开关（AUDIO_AMP_ENABLE_GPIO=-1），跳过");
#endif
    }

    /* 给功放上电并等待其稳定；重复调用无副作用。 */
    void AmpPowerOn() {
#if AUDIO_AMP_ENABLE_GPIO >= 0
        if (amp_powered_) {
            return;
        }
        gpio_set_level(static_cast<gpio_num_t>(AUDIO_AMP_ENABLE_GPIO), 1);
        amp_powered_ = true;
        vTaskDelay(pdMS_TO_TICKS(AMP_POWER_SETTLE_MS));  // 等功放内部上电复位完成
        ESP_LOGI(TAG, "功放已上电（IO%d=高）", AUDIO_AMP_ENABLE_GPIO);
#endif
    }

    /* 给功放断电：立即静音，且不依赖软件是否还有残留音频。 */
    void AmpPowerOff() {
#if AUDIO_AMP_ENABLE_GPIO >= 0
        if (!amp_powered_) {
            return;
        }
        gpio_set_level(static_cast<gpio_num_t>(AUDIO_AMP_ENABLE_GPIO), 0);
        amp_powered_ = false;
        ESP_LOGI(TAG, "功放已断电（IO%d=低）", AUDIO_AMP_ENABLE_GPIO);
#endif
    }

    /* ==================== 舵机 ==================== */

    i2c_master_bus_handle_t CreateVisionBus(gpio_num_t sda, gpio_num_t scl) {
        /* 注意：这里不能用 .flags.enable_internal_pullup 这种嵌套的指定初始化 ——
         * C++ 只允许 .成员 = 值（sh1106.c 是 C 文件才可以那么写），所以逐个赋值。 */
        i2c_master_bus_config_t cfg = {};
        cfg.i2c_port = VISION_I2C_PORT;
        cfg.sda_io_num = sda;
        cfg.scl_io_num = scl;
        cfg.clk_source = I2C_CLK_SRC_DEFAULT;
        cfg.glitch_ignore_cnt = 7;
        cfg.flags.enable_internal_pullup = true; /* 打开内部上拉，增强抗干扰 */

        i2c_master_bus_handle_t bus = nullptr;
        if (i2c_new_master_bus(&cfg, &bus) != ESP_OK) {
            return nullptr;
        }
        return bus;
    }

    /* 在某条总线上找视觉模块；返回找到的 7 位地址，0 = 没找到。 */
    uint8_t ProbeVisionAddress(i2c_master_bus_handle_t bus) {
        if (bus == nullptr) {
            return 0;
        }
        const uint8_t list[2] = {VISION_I2C_ADDR_ESP32CAM, VISION_I2C_ADDR_WONDERCAM};
        for (uint8_t addr : list) {
            if (i2c_master_probe(bus, addr, 30) == ESP_OK) {
                return addr;
            }
        }
        return 0;
    }

    /* 把两个脚当普通输入读电平：空闲时都应该是高（有上拉）。
     * 读到 0 就说明短路 / 接错脚 / 模块把线拉死了 —— 这是纯硬件判据，
     * 不需要模块配合，所以模块完全没固件时也能用。 */
    void LogLineLevels(gpio_num_t sda, gpio_num_t scl) {
        gpio_config_t cfg = {};
        cfg.pin_bit_mask = (1ULL << (int)sda) | (1ULL << (int)scl);
        cfg.mode = GPIO_MODE_INPUT;
        cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        cfg.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&cfg);
        vTaskDelay(pdMS_TO_TICKS(5));

        const int sda_lv = gpio_get_level(sda);
        const int scl_lv = gpio_get_level(scl);
        ESP_LOGW(TAG, "引脚电平自检：SDA(GPIO%d)=%d  SCL(GPIO%d)=%d（空闲时两个都应该是 1）",
                 (int)sda, sda_lv, (int)scl, scl_lv);
        if (sda_lv == 0 || scl_lv == 0) {
            ESP_LOGW(TAG, "  ★ 有引脚被拉在低电平：说明这两个脚不是悬空状态 ——");
            ESP_LOGW(TAG, "    要么接错脚/短路，要么模块正把线拉死（也可能是没供电的从机拖低）");
        }
    }

    /* 视觉模块挂在哪条 I2C 上：
     *  - 默认（VISION_I2C_SHARE_OLED_BUS=0）给模块一条独立总线，不和 OLED 抢带宽；
     *  - 但如果按配置的引脚找不到模块，这里会**自动去别的接法上找**：
     *      (a) 线其实插在 OLED 那一组（直接用 OLED 的总线）
     *      (b) SDA/SCL 接反了（对调后照样能通）
     *      (c) 接在备用空闲脚 13/14 上
     *    找到就用找到的那一组，并把结果打进日志。 */
    void InitializeVision() {
#if VISION_I2C_SHARE_OLED_BUS
        if (display_ == nullptr) {
            ESP_LOGE(TAG, "OLED 未初始化，拿不到 I2C 总线，视觉模块跳过");
            return;
        }
        vision_bus_ = display_->GetI2cBus();
#else
        LogLineLevels(VISION_I2C_SDA_PIN, VISION_I2C_SCL_PIN); /* 建总线前先量一下，免得被 I2C 占用后量不准 */

        vision_bus_ = CreateVisionBus(VISION_I2C_SDA_PIN, VISION_I2C_SCL_PIN);
        if (vision_bus_ == nullptr) {
            ESP_LOGE(TAG, "创建视觉模块 I2C 总线失败（SDA=%d SCL=%d），人脸追踪不可用",
                     (int)VISION_I2C_SDA_PIN, (int)VISION_I2C_SCL_PIN);
            return;
        }
        ESP_LOGI(TAG, "视觉模块专用 I2C 总线已创建：I2C_NUM_%d，SDA=GPIO%d，SCL=GPIO%d",
                 (int)VISION_I2C_PORT, (int)VISION_I2C_SDA_PIN, (int)VISION_I2C_SCL_PIN);
#endif

        bool found = (ProbeVisionAddress(vision_bus_) != 0);
        bool bus_shared_with_oled = (display_ != nullptr) &&
                                    (vision_bus_ == display_->GetI2cBus());

        if (!found) {
            ESP_LOGW(TAG, "按配置的 SDA=GPIO%d / SCL=GPIO%d 没找到模块，自动试其它接法…",
                     (int)VISION_I2C_SDA_PIN, (int)VISION_I2C_SCL_PIN);
        }

        /* (a) 线插在 OLED 那一组？在 OLED 的总线上直接探（不能再建总线占同一组脚）。 */
        if (!found && !bus_shared_with_oled && display_ != nullptr) {
            const uint8_t addr = ProbeVisionAddress(display_->GetI2cBus());
            if (addr != 0) {
                ESP_LOGI(TAG, "★ 模块其实接在 OLED 那条总线上（SDA=GPIO%d / SCL=GPIO%d，地址 0x%02X），改用它",
                         (int)OLED_SDA_PIN, (int)OLED_SCL_PIN, (unsigned)addr);
                i2c_del_master_bus(vision_bus_);
                vision_bus_ = display_->GetI2cBus();
                bus_shared_with_oled = true;
                found = true;
            }
        }

        /* (b) SDA/SCL 接反；(c) 接在备用脚上。
         *
         * ★ 关键：任何时刻**只能有一条**视觉总线。之前这里在"对调引脚"那一步
         *   又新建了一条总线，而那组脚和原来的完全相同 —— 两条 master 抢同一组
         *   GPIO，会把原来那条搞坏（现象就是后续 probe 全部 timeout）。
         *   所以改成：先删掉旧总线，试完再按需要重建。 */
        if (!found && !bus_shared_with_oled) {
            const struct {
                gpio_num_t sda;
                gpio_num_t scl;
                const char* why;
            } alternatives[] = {
                {VISION_I2C_SCL_PIN, VISION_I2C_SDA_PIN, "SDA/SCL 接反"},
                /* 注意：原来还有 GPIO13/14 两个"备用脚"候选，但现在 13/14 已经给
                 * 4 路语音继电器模块的串口用了 —— 拿它们当 I2C 探针会把继电器的
                 * UART 线拉来拉去，所以这里删掉了。想用 13/14 接视觉模块的话，
                 * 先把 config.h 里的 RELAY_UART_ENABLE 改成 0。 */
            };

            i2c_del_master_bus(vision_bus_); /* 先让出引脚，避免两条总线抢同一组 GPIO */
            vision_bus_ = nullptr;

            for (const auto& alt : alternatives) {
                i2c_master_bus_handle_t bus = CreateVisionBus(alt.sda, alt.scl);
                if (bus == nullptr) {
                    continue;
                }
                const uint8_t addr = ProbeVisionAddress(bus);
                if (addr == 0) {
                    i2c_del_master_bus(bus);
                    continue;
                }
                ESP_LOGW(TAG, "★ 找到了！模块在 SDA=GPIO%d / SCL=GPIO%d（地址 0x%02X，%s）",
                         (int)alt.sda, (int)alt.scl, (unsigned)addr, alt.why);
                ESP_LOGW(TAG, "  建议把 config.h 里的 VISION_I2C_SDA_PIN/SCL_PIN 改成这两个脚，"
                              "或者把线接回 GPIO%d / GPIO%d —— 不改也能用，但不改下次还是靠自动探测",
                         (int)VISION_I2C_SDA_PIN, (int)VISION_I2C_SCL_PIN);
                vision_bus_ = bus;
                found = true;
                break;
            }

            if (!found) {
                /* 都没找到：把配置里的那条总线重建回来，
                 * 好让后面的扫描/重试逻辑（Poll 每 2 秒会重试）有总线可用。 */
                vision_bus_ = CreateVisionBus(VISION_I2C_SDA_PIN, VISION_I2C_SCL_PIN);
                if (vision_bus_ == nullptr) {
                    ESP_LOGE(TAG, "重建视觉模块 I2C 总线失败，人脸追踪不可用");
                    return;
                }
            }
        }

        vision_cam_ = new VisionCam(vision_bus_, VISION_I2C_FORCE_ADDR);
        if (!vision_cam_->Init()) {
            /* 模块没应答不算致命错误：其它功能照常，追踪会一直显示"离线"。
             * VisionCam::Init() 内部已经把总线扫描结果打在日志里了。 */
            ESP_LOGW(TAG, "视觉模块未应答：人脸追踪暂时不可用，其它功能不受影响");
            ReportWiringHint();
        }


        /* 开机顺手做一次轻量自检（只读一次），把结论直接写进日志：
         * 用户不用开追踪、不用说话，就能从串口看出"摄像头到底通没通"。 */
        if (vision_cam_->online()) {
            const std::string verdict = vision_cam_->SelfTest(1);
            ESP_LOGI(TAG, "摄像头自检结论：%s", verdict.c_str());
        }
    }

    /* 探测单个地址。timeout_ms 必须给足：OLED 表情屏每 33ms 就整帧重刷 1024 字节，
     * 一次传输要 ≈93ms 一直占着总线，短超时会让探测"排队排不到"而误报成没有设备。 */
    bool ProbeAddr(i2c_master_bus_handle_t bus, uint8_t addr, int timeout_ms) {
        return bus != nullptr && i2c_master_probe(bus, addr, timeout_ms) == ESP_OK;
    }

    /* 扫一条**独占**的总线（视觉总线用它，因为上面没有别的流量）。
     * 注意：不要拿它去扫 OLED 那条共用总线 —— 会被 OLED 的刷新挤到超时，
     * 从而误报"一个设备都没有"（这个坑已经踩过一次）。 */
    int ScanBusAndLog(i2c_master_bus_handle_t bus, const char* label) {
        if (bus == nullptr) {
            ESP_LOGW(TAG, "  %s 总线句柄为空，跳过", label);
            return 0;
        }
        int found = 0;
        for (uint16_t addr = 0x08; addr <= 0x77; ++addr) {
            if (i2c_master_probe(bus, addr, 50) == ESP_OK) {
                ESP_LOGW(TAG, "  %s 发现设备 0x%02X", label, (unsigned)addr);
                ++found;
            }
        }
        if (found == 0) {
            ESP_LOGW(TAG, "  %s 一个设备都没有", label);
        }
        return found;
    }

    /* 模块没应答时，把"固件里用的到底是哪两个脚"说清楚，并做一次对照探测，
     * 区分"主板 I2C 本身有问题"和"模块不应答"。 */
    void ReportWiringHint() {
#if VISION_I2C_SHARE_OLED_BUS
        const char* mode = "与 OLED 共用总线";
#else
        const char* mode = "独占总线";
#endif
        ESP_LOGW(TAG, "本次配置：模块%s，SDA=GPIO%d，SCL=GPIO%d", mode,
                 (int)VISION_I2C_SDA_PIN, (int)VISION_I2C_SCL_PIN);

        const int vision_found = ScanBusAndLog(vision_bus_, "[视觉总线]");

        /* OLED 那条总线是共用总线：**只点名探几个关键地址**，而且超时给到 400ms
         * （够等完一整帧 OLED 刷新），这样才能真正判断"OLED 在不在、模块在不在"。 */
        i2c_master_bus_handle_t oled_bus = (display_ != nullptr) ? display_->GetI2cBus() : nullptr;
        if (oled_bus != nullptr && oled_bus != vision_bus_) {
            const bool oled_ok = ProbeAddr(oled_bus, OLED_I2C_ADDR, 400);
            const bool cam_here = ProbeAddr(oled_bus, VISION_I2C_ADDR_ESP32CAM, 400) ||
                                  ProbeAddr(oled_bus, VISION_I2C_ADDR_WONDERCAM, 400);
            ESP_LOGW(TAG, "[OLED 总线] OLED(0x%02X) %s；视觉模块 %s", (unsigned)OLED_I2C_ADDR,
                     oled_ok ? "有应答 ✓" : "无应答 ✗", cam_here ? "也在这一组线上！" : "不在这条总线上");

            if (cam_here) {
                ESP_LOGW(TAG, "★ 模块接在 OLED 那一组线上。两种改法：");
                ESP_LOGW(TAG, "  A) config.h 里 VISION_I2C_SHARE_OLED_BUS 改成 1（不动线）；");
                ESP_LOGW(TAG, "  B) 把模块 SDA/SCL 挪到 GPIO%d / GPIO%d。", (int)VISION_I2C_SDA_PIN,
                         (int)VISION_I2C_SCL_PIN);
            } else if (oled_ok) {
                ESP_LOGW(TAG, "结论：主板 I2C 主机是好的（OLED 能应答），所以是【模块没应答】。按顺序试：");
                ESP_LOGW(TAG, "  1) 模块是不是没插好/没供电（4 根线：5V、GND、SDA→GPIO%d、SCL→GPIO%d）；",
                         (int)VISION_I2C_SDA_PIN, (int)VISION_I2C_SCL_PIN);
                ESP_LOGW(TAG, "  2) 模块是不是正在用 Type-C 接电脑烧固件（这时它的 I2C 可能被占用）；");
                ESP_LOGW(TAG, "  3) 模块里是不是还没烧我们这份固件（网页打不开就是没烧）；");
                ESP_LOGW(TAG, "  4) SDA/SCL 接反 —— 固件已经会自动试对调，日志里会有提示；");
                ESP_LOGW(TAG, "  5) 缺上拉 —— SDA、SCL 各加 4.7kΩ 到 3.3V（内部上拉只有 ~45kΩ，太弱）。");
            } else {
                ESP_LOGW(TAG, "★ 注意：连 OLED(0x%02X) 都没有应答 —— 这条总线本身有问题，",
                         (unsigned)OLED_I2C_ADDR);
                ESP_LOGW(TAG, "  先查 OLED 那两根线（GPIO%d/GPIO%d）和共地，再看模块。",
                         (int)OLED_SDA_PIN, (int)OLED_SCL_PIN);
            }
        } else if (vision_found == 0) {
            ESP_LOGW(TAG, "提示：如果 USB 正插在模块上（在用 Type-C 烧固件），I2C 探测失败是正常的。");
        }
    }

    /* 摄像头自检的语音工具：用户问"摄像头能用吗"时调用。 */
    void RegisterVisionCheckTool() {
        McpServer::GetInstance().AddTool(
            "self.vision.check",
            "自检外接 AI 视觉模块（摄像头）是否正常：I2C 通不通、有没有识别到人脸。"
            "当用户问“摄像头能用吗 / 检查一下摄像头 / 摄像头是不是坏了 / 你能看到我吗 / "
            "看得见我吗 / 眼睛好用吗”时调用本工具。"
            "samples = 连续读几次（1~20，默认 3）：调试接线或让用户“把脸凑近点再试”时，"
            "可以设大一点（20 次约 2.4 秒），每次的原始数据都会打进串口日志。",
            PropertyList({
                Property("samples", kPropertyTypeInteger, 3, 1, 20),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                if (vision_cam_ == nullptr) {
                    return std::string("这块板子没有配置视觉模块。");
                }
                const int samples = properties["samples"].value<int>();
                return vision_cam_->SelfTest(samples);
            });
    }

    /* ==================== 4 路语音继电器模块 ==================== */

    void InitializeRelayBridge() {
        relay_bridge_.Init();
        if (!relay_bridge_.enabled()) {
            ESP_LOGW(TAG, "继电器串口桥没起来：检查 config.h 里的 RELAY_UART_* 配置");
            return;
        }
        ESP_LOGW(TAG, "继电器模块接线提醒：模块 TX 必须分压到 3.3V 再进 GPIO%d；共地；"
                      "模块用它自己的电源。协议未知时，对着模块说命令词/按按键，"
                      "日志里会出现 [波特率] RX N 字节: ... 的原始数据。",
                 (int)RELAY_UART_RX_PIN);

        /* 开机默认"放开"开关板：万一上次是在线状态（给它下过闭嘴指令）就重启了，
         * 这里先恢复它的离线语音，等真的连上网再让它闭嘴。 */
        if (strlen(RELAY_FRAME_VOICE_ON) > 0) {
            std::string err;
            if (relay_bridge_.SendHex(RELAY_FRAME_VOICE_ON, &err)) {
                ESP_LOGW(TAG, "已放开开关板的离线语音（开机默认）");
            }
        }
    }

    static const char* ChannelName(int ch)
    {
        switch (ch) {
            case 1: return "风扇（第二风扇）";
            case 2: return "灭火装置";
            case 3: return "排水（演示）";
            case 4: return "指示灯";
            default: return "未知";
        }
    }

    /* 语音通道仲裁：占住 N 毫秒，占不到就说明正在说别的 -> 本次丢弃 */
    bool VoiceReserve(int ms)
    {
        /* 调用方横跨主任务、bemfa 任务、autopilot 任务和临时重试任务：
           先读后写必须原子，否则两次并发都能通过检查 → 两段「你好小宝」叠着播，离线板必听错。 */
        static portMUX_TYPE voice_mux = portMUX_INITIALIZER_UNLOCKED;
        bool ok = false;
        portENTER_CRITICAL(&voice_mux);
        const int64_t now = esp_timer_get_time() / 1000;
        if (now >= voice_busy_until_ms_) {
            voice_busy_until_ms_ = now + ms;
            ok = true;
        }
        portEXIT_CRITICAL(&voice_mux);
        return ok;
    }

    bool VoiceBusy() const
    {
        return (esp_timer_get_time() / 1000) < voice_busy_until_ms_;
    }

    /* 状态语音（正常/空气/温度/无人/异常）：
       1) 正在说别的 -> 直接丢弃，不排队（排队是"乱"的根源）
       2) 同一条语音 20 秒内不重复 */
    void PlayStatusVoiceDeferred(const std::string& clip)
    {
        const int64_t now = esp_timer_get_time() / 1000;
        if (boot_at_ms_ != 0 && (now - boot_at_ms_) < 6000) {
            ESP_LOGI(TAG, "开机 6 秒内，跳过状态语音");
            return;
        }
        if (clip == last_status_clip_ && (now - last_status_at_ms_) < 20000) {
            ESP_LOGI(TAG, "状态语音重复，跳过");
            return;
        }
        if (!VoiceReserve(6000)) {
            ESP_LOGI(TAG, "语音通道占用中，跳过状态语音");
            return;
        }
        last_status_clip_ = clip;
        last_status_at_ms_ = now;
        Application::GetInstance().PlaySound(clip);
    }

    /* 声学联动：先播唤醒词"你好小宝"，停 1.8 秒，再播命令词。
       离线语音板听到后自己动作 —— 不需要任何接线。 */
    void SayRelayCommand(int channel, bool on, int retries_left = 3)
    {
        if (channel < 1 || channel > 4) return;
        std::string_view clip = RelayClip(channel, on);
        const int64_t now_ms = esp_timer_get_time() / 1000;
        if (boot_at_ms_ != 0 && (now_ms - boot_at_ms_) < 6000) {
            ESP_LOGI(TAG, "开机 6 秒内，跳过声学指令 CH%d", channel);
            return;
        }
        if (!VoiceReserve(5500)) {   /* 唤醒词(1.33) + 静默到 3.3 秒 + 命令词(1.33) ≈ 4.6 秒，留 0.9 秒余量 */
            /* 手动指令不能丢：语音通道被自主闭环/状态语音占住时排队重试，
               每 2.5 秒一次，最多 3 次（覆盖对方 6 秒的占用窗口）。
               重试前核对状态：期间又被反向指令覆盖就放弃，避免播过期命令。 */
            if (retries_left > 0) {
                ESP_LOGI(TAG, "语音通道占用中，2.5 秒后重试声学指令 CH%d（剩 %d 次）", channel, retries_left);
                struct RetryArgs {
                    atk_dnesp32s3m_wifi* self;
                    int channel;
                    bool on;
                    int left;
                };
                auto* args = new RetryArgs{this, channel, on, retries_left - 1};
                xTaskCreate([](void* arg) {
                    auto* a = static_cast<RetryArgs*>(arg);
                    vTaskDelay(pdMS_TO_TICKS(2500));
                    if (a->self->relay_ch_state_[a->channel - 1] != a->on) {
                        ESP_LOGI(TAG, "状态已变，取消重试声学指令 CH%d", a->channel);
                    } else if (a->self->last_cmd_spoken_on_[a->channel - 1] == a->on &&
                               esp_timer_get_time() / 1000 - a->self->last_cmd_spoken_ms_[a->channel - 1] < 10000) {
                        ESP_LOGI(TAG, "刚播过同样的命令词 CH%d，跳过重复播报", a->channel);
                    } else {
                        a->self->SayRelayCommand(a->channel, a->on, a->left);
                    }
                    delete a;
                    vTaskDelete(nullptr);
                }, "relay_retry", 3072, args, 2, nullptr);
            } else {
                ESP_LOGW(TAG, "语音通道一直占用，放弃声学指令 CH%d", channel);
            }
            return;
        }
        SpeakAcousticPair(std::string(clip), "CHx", channel, on);
    }

    /* 通道 + 目标状态 → 对应的命令词素材（打开/关闭第X路、全部关闭） */
    static std::string_view RelayClip(int channel, bool on)
    {
        switch (channel) {
            case 1: return on ? Lang::Sounds::OGG_VC_CH1_ON : Lang::Sounds::OGG_VC_CH1_OFF;
            case 2: return on ? Lang::Sounds::OGG_VC_CH2_ON : Lang::Sounds::OGG_VC_CH2_OFF;
            case 3: return on ? Lang::Sounds::OGG_VC_CH3_ON : Lang::Sounds::OGG_VC_CH3_OFF;
            case 4: return on ? Lang::Sounds::OGG_VC_CH4_ON : Lang::Sounds::OGG_VC_CH4_OFF;
            default: return Lang::Sounds::OGG_VC_ALL_OFF;
        }
    }

    /* 记录"某路刚刚真正播出了什么命令词"，重试任务据此跳过重复播报 */
    void MarkCommandSpoken(int channel, bool on)
    {
        const int64_t now_ms = esp_timer_get_time() / 1000;
        if (channel >= 1 && channel <= 4) {
            last_cmd_spoken_ms_[channel - 1] = now_ms;
            last_cmd_spoken_on_[channel - 1] = on;
        } else {
            for (int i = 0; i < 4; ++i) {
                last_cmd_spoken_ms_[i] = now_ms;
                last_cmd_spoken_on_[i] = false;
            }
        }
    }

    /* 声学桥：说「你好小宝」→ 停 1.8 秒 → 说命令词（clip），让离线板动作。
       channel > 0 时在播命令词前核对继电器状态；channel == 0 表示「全部关闭」（核对四路全关）。
       状态已经变了就丢掉这条过期命令 —— 否则会出现「灯已关掉、3 秒后又喊打开」的乱序。 */
    void SpeakAcousticPair(std::string clip, const char* label, int channel = -1, bool on = false)
    {
        voice_cmd_busy_ = true;
        struct PairArgs {
            atk_dnesp32s3m_wifi* self;
            std::string wake;
            std::string cmd;
            int channel;
            bool on;
        };
        auto* args = new PairArgs{this, std::string(Lang::Sounds::OGG_VC_WAKE), std::move(clip),
                                  channel, on};
        xTaskCreate([](void* arg) {
            auto* a = static_cast<PairArgs*>(arg);
            ESP_LOGI(TAG, "声学联动：「你好小宝」→ 1.8 秒 → 命令词");
            Application::GetInstance().PlaySound(a->wake);
            /* 唤醒词"你好小宝"素材约 1.33 秒；两句话之间留 2 秒静默 -> 3.3 秒后说命令词 */
            vTaskDelay(pdMS_TO_TICKS(3300));
            bool play_cmd = true;
            std::string_view cmd = a->cmd;
            bool cmd_on = a->on;
            if (a->channel >= 1 && a->channel <= 4) {
                const bool cur = a->self->relay_ch_state_[a->channel - 1];
                if (cur != a->on) {
                    /* 3.3 秒等待里状态被传感器/手动指令改掉了。
                       以前直接丢弃 → 只剩半句「你好小宝」；现在补播"当前状态"的命令词，
                       保证离线板听到的永远是完整一句，且停在正确状态。 */
                    cmd_on = cur;
                    cmd = RelayClip(a->channel, cur);
                    ESP_LOGI(TAG, "命令词来不及了：状态已变，改播当前状态 CH%d「%s」",
                             a->channel, cur ? "开" : "关");
                }
            } else if (a->channel == 0) {
                for (int i = 0; i < 4; ++i) {
                    if (a->self->relay_ch_state_[i]) {
                        play_cmd = false;
                        break;
                    }
                }
                if (!play_cmd) {
                    ESP_LOGI(TAG, "还有通道开着，作废本次「全部关闭」（不会再只喊半句）");
                }
            }
            if (play_cmd) {
                Application::GetInstance().PlaySound(cmd);
                a->self->MarkCommandSpoken(a->channel, cmd_on);
                /* 这句命令词真播出去了 = 离线板收到指令：把"待补关闭"标记清掉 */
                if (a->channel == 0) {
                    a->self->carried_close_mask_ = 0;
                } else if (a->channel >= 1 && a->channel <= 4) {
                    a->self->carried_close_mask_ &= ~(1 << (a->channel - 1));
                }
            }
            vTaskDelay(pdMS_TO_TICKS(3500));      /* 等命令词播完，别被状态语音打断 */
            a->self->voice_cmd_busy_ = false;
            delete a;
            vTaskDelete(nullptr);
        }, "say_acoustic", 4096, args, 2, nullptr);
    }

    /* 一键全关：本地静默清四路状态 + 播一次「你好小宝 → 全部关闭」 */
    void SayAllClose(int retries_left = 4)
    {
        const int64_t now_ms = esp_timer_get_time() / 1000;
        if (boot_at_ms_ != 0 && (now_ms - boot_at_ms_) < 6000) {
            ESP_LOGI(TAG, "开机 6 秒内，跳过声学指令 全部关闭");
            return;
        }
        /* 开播前先核对：只要还有一路必须保持开（真实传感器仍在触发），就整条作废、
           不播唤醒词——否则唤醒词播完发现不能关，喇叭里只剩半句「你好小宝」。 */
        for (int i = 0; i < 4; ++i) {
            if (relay_ch_state_[i]) {
                ESP_LOGI(TAG, "还有通道需要保持开启（CH%d），跳过「全部关闭」，不播半句", i + 1);
                return;
            }
        }
        if (!VoiceReserve(5500)) {
            /* 安全动作不能丢：语音被占用时每 1.2 秒重试，最多 4 次（演示收尾靠它尽早说出「全部关闭」） */
            if (retries_left > 0) {
                ESP_LOGI(TAG, "语音通道占用中，1.2 秒后重试声学指令 全部关闭（剩 %d 次）", retries_left);
                struct RetryArgs {
                    atk_dnesp32s3m_wifi* self;
                    int left;
                };
                auto* args = new RetryArgs{this, retries_left - 1};
                xTaskCreate([](void* arg) {
                    auto* a = static_cast<RetryArgs*>(arg);
                    vTaskDelay(pdMS_TO_TICKS(1200));
                    /* 期间用户又打开了某一路 -> 说明意图变了，别再喊「全部关闭」把它顶掉 */
                    bool all_off = true;
                    for (int i = 0; i < 4; ++i) {
                        if (a->self->relay_ch_state_[i]) {
                            all_off = false;
                            break;
                        }
                    }
                    if (all_off) {
                        a->self->SayAllClose(a->left);
                    } else {
                        ESP_LOGI(TAG, "期间有通道被重新打开，取消重试声学指令 全部关闭");
                    }
                    delete a;
                    vTaskDelete(nullptr);
                }, "allclose_retry", 3072, args, 2, nullptr);
            } else {
                ESP_LOGW(TAG, "语音通道一直占用，放弃声学指令 全部关闭");
            }
            return;
        }
        ESP_LOGI(TAG, "一键全关：「你好小宝」→「全部关闭」");
        SpeakAcousticPair(std::string(Lang::Sounds::OGG_VC_ALL_OFF), "ALL", 0, false);
    }

    /* 串行补发若干路的「关闭第X路」：每对唤醒词+命令词约 6 秒，
       期间等语音通道空出来，避免两路同时抢唯一语音通道、后一条被重试耗尽而丢失。 */
    void VoiceCloseChannels(int mask)
    {
        mask &= 0xF;
        if (mask == 0) return;
        struct SeqArgs { atk_dnesp32s3m_wifi* self; int mask; };
        auto* args = new SeqArgs{this, mask};
        if (xTaskCreate([](void* arg) {
            auto* a = static_cast<SeqArgs*>(arg);
            auto* self = a->self;
            const int want = a->mask;
            delete a;
            for (int ch = 1; ch <= 4; ++ch) {
                if ((want & (1 << (ch - 1))) == 0) continue;
                bool free = false;
                for (int i = 0; i < 100; ++i) {
                    if (!self->VoiceBusy()) { free = true; break; }
                    vTaskDelay(pdMS_TO_TICKS(200));
                }
                if (!free) {
                    ESP_LOGW(TAG, "语音通道一直占用，补发关闭 CH%d 先跳过", ch);
                    continue;
                }
                self->SayRelayCommand(ch, false);
                vTaskDelay(pdMS_TO_TICKS(6200));   /* 一对播完再补下一路 */
            }
            vTaskDelete(nullptr);
        }, "close_seq", 3072, args, 2, nullptr) != pdPASS) {
            delete args;
        }
    }

    /* 输出一路继电器；没接线/没标定帧时只记日志，不影响其它功能 */
    bool RelaySet(int channel, bool on, bool silent = false)
    {
        if (channel < 1 || channel > 4) return false;
        if (relay_ch_state_[channel - 1] == on) return true;   /* 不重复发 */
        relay_ch_state_[channel - 1] = on;
        if (on) {
            carried_close_mask_ &= ~(1 << (channel - 1));   /* 又打开了：不再需要补关闭 */
        }
#if RELAY_BRIDGE_ENABLE
        if (!relay_bridge_.enabled()) {
            relay_ch_state_[channel - 1] = !on;   /* 失败回滚，账本别和物理状态对不上 */
            ESP_LOGW(TAG, "继电器桥未就绪，CH%d(%s) %s 未下发", channel, ChannelName(channel), on ? "开" : "关");
            return false;
        }
        const std::string frame = LookupRelayFrame(channel, on);
        if (frame.empty()) {
            relay_ch_state_[channel - 1] = !on;
            ESP_LOGW(TAG, "继电器 CH%d 帧未标定", channel);
            return false;
        }
        std::string err;
        if (!relay_bridge_.SendHex(frame, &err)) {
            relay_ch_state_[channel - 1] = !on;
            ESP_LOGW(TAG, "继电器 CH%d 发送失败：%s", channel, err.c_str());
            return false;
        }
#endif
        ESP_LOGI(TAG, "▶ 继电器 CH%d %s（%s）", channel, on ? "开" : "关", ChannelName(channel));
        if (silent) {
            /* 演示重置用：只动账本，不播语音，避免"关闭二路"把"打开二路"顶掉。
               但离线板听不到静默指令，所以演示期间置关要记一笔"待补发"，收尾时真的说一遍关闭。
               注意：非演示的静默关（小程序排风开关、一键全关）不记账——否则 15 秒后
               会突然冒出一句「你好小宝→关闭第一路」，用户在做声光报警时听到会以为按错了。 */
            if (!on && demo_mode_ >= 0) carried_close_mask_ |= (1 << (channel - 1));
        } else if (channel <= 4) {
            /* CH1~CH4 都播声学指令（2026-11-26 放开 CH4）：
               CH4 手动指令（小程序/AI「打开第四路」）要能落地，只能走声学桥；
               自动亮灯路径（TriggerAlarm/演示重置）全部是 silent=true，不会喊话，
               所以不存在"频繁喊第四路"的噪音问题。
               CH3 只由烟雾演示触发，无需限频。 */
            SayRelayCommand(channel, on);
        }
        return true;
    }

    /* 按 channel + action 查 config.h 里标定好的帧。返回空串表示那一路还没标定。 */
    std::string LookupRelayFrame(int channel, bool on) {
        const char* frames[4][2] = {
            {RELAY_FRAME_CH1_OFF, RELAY_FRAME_CH1_ON},
            {RELAY_FRAME_CH2_OFF, RELAY_FRAME_CH2_ON},
            {RELAY_FRAME_CH3_OFF, RELAY_FRAME_CH3_ON},
            {RELAY_FRAME_CH4_OFF, RELAY_FRAME_CH4_ON},
        };
        if (channel < 1 || channel > 4) {
            return std::string();
        }
        return std::string(frames[channel - 1][on ? 1 : 0]);
    }

    void RegisterRelayTools() {
        auto& mcp = McpServer::GetInstance();

        /* 控制继电器（协议标定好之后才有用） */
        mcp.AddTool(
            "self.relay.control",
            "控制 4 路语音继电器模块的某一路。当用户说“打开第一路继电器 / 把三号开关合上 / "
            "关掉第二路 / 开灯 / 开风机”时调用。channel = 1~4；action = on（吸合）/ off（断开）。"
            "如果返回“协议还没标定”，说明 config.h 里的帧还没填，需要先用 self.relay.sniff 抓包。",
            PropertyList({
                Property("channel", kPropertyTypeInteger, 1, 1, 4),
                Property("action", kPropertyTypeString, std::string("on")),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                /* 四路执行器在离线语音板上，只能靠声学桥动作：必须走 RelaySet（会播
                   「你好小宝→打开/关闭第X路」并更新账本），不能直接发串口帧假装成功。 */
                const int channel = properties["channel"].value<int>();
                const std::string action = properties["action"].value<std::string>();
                bool want = false;
                if (action == "on" || action == "open" || action == "true" || action == "1" || action == "开") {
                    want = true;
                } else if (action == "off" || action == "close" || action == "false" || action == "0" || action == "关") {
                    want = false;
                } else {
                    return std::string("action 只支持 on / off。");
                }
                if (want && channel == 1 && flame_detected_) {
                    return std::string("检测到明火，不能打开排风（会助燃）。");
                }
                if (!want && channel == 2 && flame_detected_) {
                    return std::string("检测到明火，不能关闭灭火装置。");
                }
                if (!RelaySet(channel, want)) {
                    if (channel < 1 || channel > 4) {
                        return std::string("通道号必须是 1~4。");
                    }
                    return std::string("下发失败了：继电器状态没有变化，请看串口日志。");
                }
                return std::string("已下发：第 ") + std::to_string(channel) + " 路" +
                       (want ? "打开" : "关闭") + "。离线语音板听到命令词后动作（约 4~5 秒后生效）。";
            });

        /* 直接发任意十六进制（协议未知时用来试探：发一帧看哪路继电器会响） */
        mcp.AddTool(
            "self.relay.send_raw",
            "直接给继电器模块发一串十六进制数据，用于协议未标定时的试探。"
            "当用户说“给继电器模块发 A0 01 01 A2 试试”时调用。hex 形如 “A0 01 01 A2”。",
            PropertyList({
                Property("hex", kPropertyTypeString, std::string("")),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                const std::string hex = properties["hex"].value<std::string>();
                if (hex.empty()) {
                    return std::string("hex 不能为空，例如 “A0 01 01 A2”。");
                }
                std::string err;
                if (!relay_bridge_.SendHex(hex, &err)) {
                    return std::string("发送失败：") + err;
                }
                return std::string("已发送：") + hex + "。如果哪一路继电器“咔”了一声，" +
                       "就把这帧告诉我，我写进 config.h。";
            });

        /* 抓包 / 扫波特率 / 看最近收到的数据 */
        mcp.AddTool(
            "self.relay.sniff",
            "调试 4 路语音继电器模块的串口：action=start 开始抓包（日志会打印原始字节）、"
            "action=sweep 轮流切换波特率抓包（9600/19200/38400/57600/115200，每档 3 秒）、"
            "action=dump 读出最近收到的字节、action=clear 清空、action=stop 停止扫波特率。"
            "当用户说“继电器模块的协议抓一下 / 波特率不对 / 看看模块发的是什么”时调用。",
            PropertyList({
                Property("action", kPropertyTypeString, std::string("dump")),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                if (!relay_bridge_.enabled()) {
                    return std::string("继电器串口没启用，先把 config.h 里 RELAY_UART_ENABLE 改成 1。");
                }
                const std::string action = properties["action"].value<std::string>();
                if (action == "sweep") {
                    relay_bridge_.SetBaudSweep(true);
                    return std::string("开始扫波特率：现在对模块说它的命令词、或按它的按键，"
                                       "持续十来秒。串口日志里每个档位会打一行「波特率切到 X」，"
                                       "哪个档位下打印的字节是整齐的帧，哪个就是对的。");
                }
                if (action == "start") {
                    relay_bridge_.SetBaudSweep(false);
                    relay_bridge_.ClearRecent();
                    return std::string("开始抓包（波特率 ") + std::to_string(relay_bridge_.baud_rate()) +
                           "）：现在对模块说命令词或按按键，原始字节会打进串口日志。";
                }
                if (action == "stop") {
                    relay_bridge_.SetBaudSweep(false);
                    return std::string("已停止扫波特率。");
                }
                if (action == "clear") {
                    relay_bridge_.ClearRecent();
                    return std::string("抓包缓冲已清空。");
                }
                const std::string dump = relay_bridge_.DumpRecent(64);
                if (dump.empty()) {
                    return std::string("最近没收到任何数据（累计 ") +
                           std::to_string(relay_bridge_.rx_total()) +
                           " 字节）。检查：模块 TX 有没有接、有没有分压、有没有共地、"
                           "波特率对不对（可用 action=sweep 扫）。";
                }
                return std::string("最近收到的原始字节（最旧→最新）：") + dump;
            });
    }

    /* ==================== LoRa（正点原子 ATK-LORA-01） ==================== */

    /* 开机检测任务：等系统起来后探测 LoRa，把结果写到 OLED。 */
    static void LoraProbeTask(void* arg) {
        auto* self = static_cast<atk_dnesp32s3m_wifi*>(arg);
        vTaskDelay(pdMS_TO_TICKS(3000));
        std::string detail;
        const bool ok = self->lora_bridge_.Probe(&detail);
        ESP_LOGI(TAG, "LoRa 检测%s：%s", ok ? "成功" : "失败", detail.c_str());
        /* 不在这里刷 OLED：屏幕 I2C 异常时 SetChatMessage 会卡 30 秒，
         * 让 self.lora.probe 看起来像“一直在测试”。 */
        vTaskDelete(nullptr);
    }

    void StartLoraProbe() {
#if LORA_UART_ENABLE && LORA_PROBE_ON_BOOT
        xTaskCreate(LoraProbeTask, "lora_probe", 4096, this, 2, nullptr);
#endif
    }

    void InitializeLoraBridge() {
        /* 收到远端节点的合法帧 → 打日志 + 按类型处理（告警会响提示音、文本会显示在 OLED 上） */
        lora_bridge_.SetFrameHandler(
            [this](uint8_t dst, uint8_t src, uint8_t type, uint8_t seq, const std::string& payload) {
                if (dst != LORA_BROADCAST && dst != (uint8_t)LORA_NODE_ID) {
                    return; /* 不是发给我的 */
                }
                ESP_LOGI(TAG, "LoRa 收到帧: src=%u type=0x%02X seq=%u 负载=%s", (unsigned)src,
                         (unsigned)type, (unsigned)seq, payload.c_str());

                /* 心跳请求 → 回 Pong（这样远端能确认双向都通） */
                if (type == kLoraPing) {
                    std::string err;
                    lora_bridge_.SendFrame(src, kLoraPong, "ai-board", &err);
                    return;
                }

                /* 转成一句话，给 OLED 显示；告警再响一声提示音（本地音效，断网也能用） */
                std::string line;
                switch (type) {
                    case kLoraAlert:
                        line = "远端告警: " + payload;
                        Application::GetInstance().PlaySound(Lang::Sounds::OGG_EXCLAMATION);
                        break;
                    case kLoraReport:
                        line = "远端上报: " + payload;
                        break;
                    case kLoraText:
                        line = payload;
                        break;
                    case kLoraPong:
                        line = "远端节点在线";
                        break;
                    default:
                        return;
                }
                /* 不直接刷 OLED：屏幕 I2C 异常时会卡住 LoRa 接收任务 */
                ESP_LOGI(TAG, "LoRa 消息: %s", line.c_str());
            });
        lora_bridge_.Init();
        StartLoraProbe();
#if LORA_UART_ENABLE
        ESP_LOGW(TAG, "LoRa 提醒：模块 TXD→GPIO%d、RXD→GPIO%d、MD0→3.3V（透传；接 GND 则进 AT 模式"
                      "115200）、AUX 可不接、天线先装；透传默认 9600 8N1，两块模块的信道/地址/"
                      "空中速率必须一致；本机节点号=%d",
                 (int)LORA_UART_RX_PIN, (int)LORA_UART_TX_PIN, (int)LORA_NODE_ID);
#endif

#if LORA_TX_STRESS_TEST
        xTaskCreate([](void* arg) {
            auto* self = static_cast<atk_dnesp32s3m_wifi*>(arg);
            vTaskDelay(pdMS_TO_TICKS(20000)); /* 等 Wi-Fi/LoRa 稳定 */
            ESP_LOGI(TAG, "LoRa TX 压力测试开始：1000 包，间隔 100ms");
            int ok = 0;
            for (int i = 1; i <= 1000; ++i) {
                char buf[32];
                snprintf(buf, sizeof(buf), "TXSTRESS %d", i);
                std::string err;
                if (self->lora_bridge_.SendTextDirect(buf, &err)) {
                    ++ok;
                } else {
                    ESP_LOGW(TAG, "TX 压力测试第 %d 包失败：%s", i, err.c_str());
                }
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            ESP_LOGI(TAG, "LoRa TX 压力测试完成：%d/1000", ok);
            vTaskDelete(nullptr);
        }, "lora_tx_stress", 4096, this, 2, nullptr);
#endif
    }

    void RegisterLoraTools() {
        auto& mcp = McpServer::GetInstance();

        /* 注意：不要注册 self.lora.probe。
         * Probe() 会拿 LoRa 互斥锁并 vTaskSuspend(RxTask)，在部分时序下会一直占着锁，
         * 之后 self.lora.send 永远返回“串口忙”。检测模块请用 GPIO 空闲电平/日志。 */

        mcp.AddTool(
            "self.lora.send",
            "通过 LoRa 无线串口把一句话（或一串十六进制）发到空中。"
            "当用户说“用 LoRa 发一句：三号机房温度过高 / 给网关发个消息 / 空中发一段”时调用。"
            "data = 要发的内容；hex = true 时把 data 当十六进制（AT 指令自测用）。"
            "⚠️ 需要两块 LoRa 参数一致才能互通；透传时 MD0 接 GND。",
            PropertyList({
                Property("data", kPropertyTypeString, std::string("")),
                Property("hex", kPropertyTypeBoolean, false),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                if (!lora_bridge_.enabled()) {
                    return std::string("LoRa 还没启用：接好线后把 config.h 里 LORA_UART_ENABLE 改成 1 重编即可。"
                                       "接线：模块 TXD→GPIO11、RXD→GPIO12、MD0→3.3V（透传模式）、VCC→5V、"
                                       "共地，天线先装。透传默认 9600 8N1。");
                }
                const std::string data = properties["data"].value<std::string>();
                const bool as_hex = properties["hex"].value<bool>();
                if (data.empty()) {
                    return std::string("data 不能为空。");
                }
                std::string err;
                if (as_hex) {
                    /* 十六进制原样发（AT 指令自测用） */
                    if (!lora_bridge_.SendHex(data, &err)) {
                        return std::string("LoRa 发送失败：") + err;
                    }
                    return std::string("已按原始十六进制发出：") + data;
                }
                /* 文本 → 按帧协议发出（type=0x30 纯文本），远端节点能原样显示 */
                if (!lora_bridge_.SendFrame(LORA_BROADCAST, kLoraText, data, &err)) {
                    return std::string("LoRa 发送失败：") + err;
                }
                return std::string("已通过 LoRa 发出（广播）：") + data;
            });

        mcp.AddTool(
            "self.lora.node_cmd",
            "给远端 LoRa 节点下达一条控制指令。当用户说“让远端节点打开继电器 / 告诉二号节点重启 / "
            "给节点发指令”时调用。node = 目标节点号（默认 2）；cmd = 指令名（如 relay1 / led / reboot）；"
            "value = 参数（如 on / off / 1 / 0，可留空）。",
            PropertyList({
                Property("node", kPropertyTypeInteger, 2, 1, 254),
                Property("cmd", kPropertyTypeString, std::string("")),
                Property("value", kPropertyTypeString, std::string("")),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                if (!lora_bridge_.enabled()) {
                    return std::string("LoRa 还没启用（config.h 里 LORA_UART_ENABLE=0）。");
                }
                const int node = properties["node"].value<int>();
                const std::string cmd = properties["cmd"].value<std::string>();
                const std::string value = properties["value"].value<std::string>();
                if (cmd.empty()) {
                    return std::string("cmd 不能为空，例如 relay1 / led / reboot。");
                }
                std::string payload = cmd;
                if (!value.empty()) {
                    payload += "=" + value;
                }
                std::string err;
                if (!lora_bridge_.SendFrame((uint8_t)node, kLoraCommand, payload, &err)) {
                    return std::string("LoRa 发送失败：") + err;
                }
                return std::string("已给节点 ") + std::to_string(node) + " 发送指令：" + payload;
            });

        mcp.AddTool(
            "self.lora.status",
            "查看 LoRa 最近收到了什么数据、有没有启用。当用户问“LoRa 收到消息了吗 / LoRa 通不通”时调用。",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                (void)properties;
                if (!lora_bridge_.enabled()) {
                    return std::string("LoRa 未启用（config.h 里 LORA_UART_ENABLE=0）。");
                }
                const std::string hex = lora_bridge_.DumpRecent(64, true);
                if (hex.empty()) {
                    return std::string("LoRa 已启用（UART") + std::to_string(LORA_UART_PORT) + "，" +
                           std::to_string(lora_bridge_.baud_rate()) +
                           " 8N1，透传模式），但最近没收到任何数据（累计 0 字节）。";
                }
                return std::string("LoRa 最近收到（十六进制）：") + hex + "  文本：" +
                       lora_bridge_.DumpRecent(64, false);
            });
    }

    /* ==================== 联网成功播报 ==================== */

    /*
     * 网络状态变化时播报一句：连上 → 「我已经连好网络，请您吩咐」；
     * 断开 → 「网络断开了，我会自动重连」；同时在 OLED 上显示同一句。
     *
     * 这两句语音都是**本地资源**（main/assets/locales/zh-CN/ 下的 ogg，16kHz 单声道
     * Ogg Opus，60ms 帧，和项目里其它提示音一致），不依赖云端，立刻能说。
     *
     * 改词：tools/voice/make_voice.ps1 -Text "要说的话" 重跑，再编译即可。
     */
    void RegisterNetworkAnnouncement() {
        InstallNetworkAnnouncementWrapper();
    }

    /*
     * 把唯一的回调槽装上我们的包装器：先播报，再转发应用的回调。
     * 应用之后调用 SetNetworkEventCallback() 会走上面的 override，被链在后面。
     */
    void InstallNetworkAnnouncementWrapper() {
        WifiBoard::SetNetworkEventCallback([this](NetworkEvent event, const std::string& data) {
            AnnounceNetworkChange(event, data);
#if BEMFA_ALARM_ENABLE
            if (event == NetworkEvent::Connected) {
                bemfa_alarm_.SetDemoHandler([]() {
                    Application::GetInstance().Schedule([]() {
                        Application::GetInstance().PlaySound(Lang::Sounds::OGG_DEMO);
                    });
                });
                bemfa_alarm_.SetValueCommandHandler([this](const std::string& cmd, const std::string& value) {
                    if (cmd == "emotion") {
                        Application::GetInstance().Schedule([this, value]() {
                            if (display_ != nullptr) display_->SetEmotion(value.c_str());
                        });
                    } else if (cmd == "text" || cmd == "message") {
                        Application::GetInstance().Schedule([this, value]() {
                            if (display_ != nullptr) display_->SetChatMessage("assistant", value.c_str());
                        });
                    } else if (cmd == "volume") {
                        int v = atoi(value.c_str());
                        if (v < 0) v = 0;
                        if (v > 100) v = 100;
                        auto codec = Board::GetInstance().GetAudioCodec();
                        if (codec) codec->SetOutputVolume(v);
                    } else if (cmd == "auto_voice") {
                        // 验收调试：auto_voice 0/1/2/3/4 播放对应状态语音；auto_voice all 连播全部
                        if (value == "all") {
                            PlayAllPreRecorded();
                            return;
                        }
                        if (!value.empty() && (value[0] == 's' || value[0] == 'S')) {
                            int scene = atoi(value.c_str() + 1);
                            if (scene < 1) scene = 1;
                            if (scene > 5) scene = 5;   /* 1正常 2空气差 3积水 4火焰 5烟雾 */
                            PlayDemoScene(scene);
                            return;
                        }
                        int m = atoi(value.c_str());
                        Application::GetInstance().Schedule([m]() {
                            auto& a = Application::GetInstance();
                            switch (m) {
                                case 0: a.PlaySound(Lang::Sounds::OGG_AUTO_CRITICAL); break;
                                case 1: a.PlaySound(Lang::Sounds::OGG_AUTO_AIR); break;
                                case 2: a.PlaySound(Lang::Sounds::OGG_AUTO_HOT); break;
                                case 3: a.PlaySound(Lang::Sounds::OGG_AUTO_IDLE); break;
                                default: a.PlaySound(Lang::Sounds::OGG_AUTO_NORMAL); break;
                            }
                        });
                    } else if (cmd == "relay_all" || cmd == "alloff" || cmd == "all_off") {
                        ESP_LOGI(TAG, "远程指令：一键全关四路（声学桥）");
                        RelaySet(1, false, true);
                        /* CH2 是灭火装置：真着火时"应急全关"不能把灭火关掉 */
                        if (!flame_detected_) {
                            RelaySet(2, false, true);
                        } else {
                            ESP_LOGW(TAG, "明火仍在燃烧：保留 CH2 灭火装置不关");
                        }
                        RelaySet(3, false, true);
                        RelaySet(4, false, true);
                        SetFan(false, true);
                        SayAllClose();   /* CH2 还开时它会自己作废，不会只喊半句 */
                        PublishSensorState();
                    } else if (cmd == "relay" || cmd.rfind("relay", 0) == 0) {
                        /* AI/小程序控制第几路：走 RelaySet 而不是直接发串口帧，
                           这样 CH1~CH3 会同时播声学指令，离线板也能跟着动作 */
                        bool on = (value == "on" || value == "true" || value == "1");
                        int channel = 1;
                        if (cmd.size() > 5) channel = atoi(cmd.c_str() + 5);
                        if (channel < 1 || channel > 4) channel = 1;
                        if (flame_detected_ && channel == 1 && on) {
                            ESP_LOGW(TAG, "拒绝打开 CH1 第二风扇：检测到明火（会助燃）");
                            return;
                        }
                        if (flame_detected_ && channel == 2 && !on) {
                            ESP_LOGW(TAG, "拒绝关闭 CH2 灭火装置：明火仍在燃烧");
                            return;
                        }
                        ESP_LOGI(TAG, "远程/指令控制第 %d 路：%s", channel, on ? "开" : "关");
                        RelaySet(channel, on);
                    }
                });
                bemfa_alarm_.Start([this](const std::string& cmd, bool on) {
                    if (cmd == "fan") {
                        if (on && flame_detected_) {
                            /* 硬约束：明火时开排风=送氧助燃，直接拒绝 */
                            ESP_LOGW(TAG, "拒绝开排风：检测到明火（会助燃）");
                        } else {
                            SetFan(on, true);
                            /* 设备直控的「顶部排风」只静默同步第二风扇（USART 帧），不播声学桥：
                               用户点排风开关时不需要听「你好小宝→打开第一路」，
                               真正的双风扇声学联动留在「演示场景 2/5」和空气差自动逻辑里 */
                            RelaySet(1, on, true);
                            PublishSensorState();
                        }
                    } else if (cmd == "alarm") {
                        if (on) {
                            TriggerAlarm("remote", BEMFA_ALARM_AUTO_OFF_MS);
                        } else {
                            SetAlarm(false);
                        }
                    } else if (cmd == "soundtest") {
                        /* 声光自检：0.4 秒一翻共 6 次，用来判断模块/线/极性 */
                        StartSoundSelfTest();
                    }
                });
            }
#endif
            if (app_network_callback_) {
                app_network_callback_(event, data);
            }
        });
    }

    /*
     * 两台语音助手的仲裁。
     *
     *   AI 板有网 → 给开关板发 RELAY_FRAME_VOICE_OFF，让它别抢控制权
     *               （否则两边都认"威尔尼斯"，一句话触发两个助手）
     *   AI 板断网 → 发 RELAY_FRAME_VOICE_ON，放开开关板，让它离线语音接管
     *
     * 帧还没标定（config.h 里是空串）时只打日志提醒，不做任何事。
     */
    void ArbitrateRelayVoiceAssistant(bool ai_board_online) {
        const char* frame = ai_board_online ? RELAY_FRAME_VOICE_OFF : RELAY_FRAME_VOICE_ON;
        if (strlen(frame) == 0) {
            ESP_LOGW(TAG, "语音助手仲裁：%s，但 RELAY_FRAME_VOICE_%s 还没标定（config.h 里是空的）",
                     ai_board_online ? "AI 板有网，应让开关板闭嘴" : "AI 板断网，应放开开关板",
                     ai_board_online ? "OFF" : "ON");
            return;
        }
        if (!relay_bridge_.enabled()) {
            ESP_LOGW(TAG, "语音助手仲裁：继电器串口没启用，跳过");
            return;
        }
        std::string err;
        if (relay_bridge_.SendHex(frame, &err)) {
            ESP_LOGW(TAG, "语音助手仲裁：已给开关板发 %s（%s）",
                     ai_board_online ? "闭嘴" : "放开", frame);
        } else {
            ESP_LOGW(TAG, "语音助手仲裁：发送失败 %s", err.c_str());
        }
    }

    /* 联网/断网时播报提示音 + 在 OLED 上显示同一句（事件可能来自 WiFi 任务，切回主任务） */
    void AnnounceNetworkChange(NetworkEvent event, const std::string& data) {
        const bool connected = (event == NetworkEvent::Connected);
        const bool lost = (event == NetworkEvent::Disconnected);
        if (!connected && !lost) {
            return;
        }
        /* 限流：网络抖动时会反复断开/连上，别一直播报打扰用户 */
        const int64_t now_ms = esp_timer_get_time() / 1000;
        if (now_ms - last_announce_ms_ < kAnnounceMinIntervalMs) {
            return;
        }
        last_announce_ms_ = now_ms;
        ESP_LOGI(TAG, "%s（%s）→ 播报提示", connected ? "网络已连接" : "网络已断开", data.c_str());

        /* 两台"语音助手"的仲裁：有网时让开关板闭嘴（由 AI 板全权控制继电器），
         * 断网时放开开关板，让它的离线语音接管。帧还没标定时只打日志。 */
        ArbitrateRelayVoiceAssistant(connected);

        Application::GetInstance().Schedule([this, connected]() {
            auto& app = Application::GetInstance();
            app.PlaySound(connected ? Lang::Sounds::OGG_NETREADY : Lang::Sounds::OGG_NETLOST);
            if (display_ != nullptr) {
                display_->SetChatMessage("assistant", connected ? "我已经连好网络，请您吩咐"
                                                                : "网络断开了，我会自动重连");
            }
        });
    }

    /* 把当前追踪状态拼成一句中文，交给模型去回应用户。 */
    static void PowerOffTimerCallback(void* arg) {
        static_cast<atk_dnesp32s3m_wifi*>(arg)->FinalizePowerOff();
    }

    void FinalizePowerOff() {
        if (!powered_off_) {
            return;
        }
        auto& app = Application::GetInstance();
        auto& audio = app.GetAudioService();

        // 1) 先断音频通道：让云端再也送不进 TTS 数据（结合门闸彻底堵死"关机后还在说话"）
        app.CloseAudioChannelForPowerOff();

        // 2) 再关唤醒词与麦克风输入
        if (audio.IsWakeWordRunning()) {
            audio.EnableWakeWordDetection(false);
        }
        if (auto* codec = GetAudioCodec()) {
            codec->EnableInput(false);
        }

        // 3) 最后给功放断电 —— 告别语此时已播完，之后物理上不可能再出声
        vTaskDelay(pdMS_TO_TICKS(150));  // 留出时间让功放的最后一个采样播完，避免"咔"声
        AmpPowerOff();

        ESP_LOGI(TAG, "软关机完成：告别语已播完，音频通道已断，功放已断电");
    }

    void ApplyPowerOff() {
        auto& app = Application::GetInstance();
        auto& audio = app.GetAudioService();

        // 先把"关机门闸"落下：此后唤醒词、云端 TTS、新对话全部丢弃。
        // 注意本地告别语走的是 PlaySound 播报队列，不受门闸影响，仍能正常播完。
        app.SetPowerOffGate(true);

        // 中止正在进行的播报，并清空待发送队列，避免把残渣发给服务器
        app.AbortSpeaking(kAbortReasonNone);
        while (audio.PopPacketFromSendQueue())
            ;

        // 熄屏
        if (display_ != nullptr) {
            display_->SetPowerSaveMode(true);
        }
        // 说再见（本地音频，不需要联网）
        app.PlaySound(Lang::Sounds::OGG_POWER_OFF_GOODBYE);
        ESP_LOGI(TAG, "软关机：已拦下新对话，屏幕已熄，正在播放告别语");

        if (power_off_timer_ != nullptr) {
            esp_timer_stop(power_off_timer_);
            esp_timer_start_once(power_off_timer_, POWER_OFF_FINALIZE_DELAY_MS * 1000ULL);
        } else {
            FinalizePowerOff();
        }
    }

    void ApplyPowerOn() {
        auto& app = Application::GetInstance();
        muted_ = false;
        if (power_off_timer_ != nullptr) {
            esp_timer_stop(power_off_timer_);
        }

        // 先给功放上电并等它稳定，再开门闸 —— 否则问候语的前几个字会被吃掉
        AmpPowerOn();

        // 开门闸：恢复接收唤醒词与云端播报
        app.SetPowerOffGate(false);

        if (auto* codec = GetAudioCodec()) {
            codec->EnableInput(true);
        }
        app.GetAudioService().EnableWakeWordDetection(true);
        if (display_ != nullptr) {
            display_->SetPowerSaveMode(false);
        }

        app.PlaySound(Lang::Sounds::OGG_POWER_ON_GREETING);
        ESP_LOGI(TAG, "开机：功放已上电，门闸已开，麦克风与唤醒词已恢复，正在播放问候语");
    }

    void TogglePower() {
        powered_off_ = !powered_off_;
        if (powered_off_) {
            ApplyPowerOff();
        } else {
            ApplyPowerOn();
        }
    }

    /* 双击白键：清空已保存的 WiFi 并重新进入配网模式。 */
    void ResetWifiAndReconfigure() {
        ESP_LOGW(TAG, "重置配网：清空已保存的 WiFi 并进入配网模式");
        if (display_ != nullptr) {
            display_->ShowNotification(Lang::Strings::ENTERING_WIFI_CONFIG_MODE);
        }
        SsidManager::GetInstance().Clear();
        EnterWifiConfigMode();
    }

    /* ==================== 音量 ==================== */

    void StepVolume(int delta) {
        auto* codec = GetAudioCodec();
        if (codec == nullptr) {
            return;
        }
        int volume = codec->output_volume() + delta;
        // 加到最高后回绕到最小（按需求），减到最低则回到最大。
        if (volume > 100) {
            volume = VOLUME_WRAP_MIN;
        } else if (volume < VOLUME_WRAP_MIN) {
            volume = 100;
        }
        codec->SetOutputVolume(volume);
        // 这个 OLED 只画表情脸，不能显示文字；走基类实现会打印到串口日志。
        if (display_ != nullptr) {
            display_->ShowNotification(Lang::Strings::VOLUME + std::to_string(volume));
        }
    }

    /* ==================== 按键 ==================== */

    /* 真正的“闭嘴”：断开麦克风输入、唤醒词、音频通道和功放供电。
     * 不是只停止聆听——云端 TTS 和本地提示音也一律不能再出声。 */
    void ApplyMute() {
        auto& app = Application::GetInstance();
        auto& audio = app.GetAudioService();

        /* 1) 门闸：拦下唤醒词、云端 TTS、新对话 */
        app.SetPowerOffGate(true);

        /* 2) 中止当前播报，清空待发送队列 */
        app.AbortSpeaking(kAbortReasonNone);
        while (audio.PopPacketFromSendQueue()) {
        }

        /* 3) 断开音频通道，云端再也送不进声音 */
        app.CloseAudioChannelForPowerOff();
        /* 状态机回到 idle，否则恢复时 StartListening 可能被忽略 */
        app.SetDeviceState(kDeviceStateIdle);

        /* 4) 关唤醒词 + 关麦克风输入 */
        if (audio.IsWakeWordRunning()) {
            audio.EnableWakeWordDetection(false);
        }
        if (auto* codec = GetAudioCodec()) {
            codec->EnableInput(false);
        }

        /* 5) 功放断电：物理上不可能再出声 */
        vTaskDelay(pdMS_TO_TICKS(100));
        AmpPowerOff();
        /* 状态切换/音频任务可能又把输入打开，这里再关一次，确保真的静音 */
        if (auto* codec = GetAudioCodec()) {
            codec->EnableInput(false);
        }
        if (audio.IsWakeWordRunning()) {
            audio.EnableWakeWordDetection(false);
        }
        muted_ = true;
        ESP_LOGI(TAG, "静音完成：唤醒词/麦克风/音频通道/功放全部断开");
    }

    void ApplyUnmute() {
        auto& app = Application::GetInstance();
        auto& audio = app.GetAudioService();

        /* 先给功放上电，再开门闸，避免提示音前几个字被吃掉 */
        AmpPowerOn();
        app.SetPowerOffGate(false);
        app.SetDeviceState(kDeviceStateIdle);
        if (auto* codec = GetAudioCodec()) {
            codec->EnableInput(true);
        }
        audio.EnableWakeWordDetection(true);
        muted_ = false;
        ESP_LOGI(TAG, "取消静音：功放/麦克风/唤醒词/音频通道已恢复");
    }

    /* 等提示音真正播完，而不是拍脑袋等固定时间。 */
    static void WaitForPlaybackIdle(Application& app) {
        vTaskDelay(pdMS_TO_TICKS(300)); /* 给解码/播放队列一点启动时间 */
        for (int i = 0; i < 30; ++i) {
            if (app.GetAudioService().IsPlaybackIdle()) {
                return;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }

    /* 单击 BOOT 后：先播完提示音，再真正静音 / 恢复。
     * 不能先切状态——会清播放队列，把提示音截断。 */
    struct BootToggleArgs {
        atk_dnesp32s3m_wifi* self;
        bool pause;
        uint32_t generation;
    };

    static void BootToggleTask(void* arg) {
        auto* args = static_cast<BootToggleArgs*>(arg);
        auto* self = args->self;
        const bool pause = args->pause;
        const uint32_t generation = args->generation;
        delete args;

        auto& app = Application::GetInstance();

        if (pause) {
            /* 先落门闸：立刻拦下云端 TTS 和唤醒词，再播本地提示音。
             * 本地 PlaySound 不受门闸影响，所以提示音仍能完整播完。 */
            app.SetPowerOffGate(true);
            app.AbortSpeaking(kAbortReasonNone);
            app.GetAudioService().ResetDecoder();
            while (app.GetAudioService().PopPacketFromSendQueue()) {
            }

            app.PlaySound(Lang::Sounds::OGG_PAUSE);
            WaitForPlaybackIdle(app);

            if (self->boot_toggle_generation_ != generation) {
                vTaskDelete(nullptr);
                return;
            }
            /* 提示音播完后，才真正断开麦克风和功放 */
            self->ApplyMute();
        } else {
            /* 先恢复功放/麦克风，再播提示音；播完后再开始聆听 */
            self->ApplyUnmute();
            app.PlaySound(Lang::Sounds::OGG_RESUME);
            WaitForPlaybackIdle(app);

            /* 提示音播完后直接走“唤醒词”路径激活对话，
             * 比 StartListening 更可靠（会等云端握手并进聆听）。 */
            app.WakeWordInvoke("威尔尼斯");
        }
        vTaskDelete(nullptr);
    }

    void StartBootToggle(bool pause) {
        ++boot_toggle_generation_;
        auto* args = new BootToggleArgs{this, pause, boot_toggle_generation_};
        if (xTaskCreate(BootToggleTask, "boot_toggle", 4096, args, 3, nullptr) != pdPASS) {
            delete args;
            ESP_LOGW(TAG, "创建 BOOT 切换任务失败");
        }
    }

    /* ==================== 自主闭环策略 ====================
     * 每 2 秒读一次传感器，状态变化时自动：
     *   异常/火焰 → 屏幕惊讶 + 字幕「检测到异常」+ 开排风
     *   空气差   → 屏幕困惑 + 字幕「空气变差，开启排风」+ 开排风
     *   温度高   → 屏幕累   + 字幕「温度偏高，开启排风」+ 开排风
     *   无人     → 屏幕困   + 字幕「无人，待机」+ 关排风
     *   正常     → 屏幕开心 + 字幕「环境正常」
     * 自动报警仍由火焰/空气传感器任务负责，这里只补充风扇/表情/字幕。
     */
    static void AutopilotTask(void* arg) {
        auto* self = static_cast<atk_dnesp32s3m_wifi*>(arg);
        while (true) {
            vTaskDelay(pdMS_TO_TICKS(2000));
            if (self->DemoActive()) {
                self->auto_last_mode_ = -1;   /* 演示期间不抢表情/字幕，结束后重置 */
                continue;
            }
            if (self->demo_mode_ >= 0) {      /* 演示刚结束：继电器回到真实传感器状态 */
                bool before[4];
                for (int i = 0; i < 4; ++i) {
                    before[i] = self->relay_ch_state_[i];   /* 演示结束时各路的逻辑状态 */
                }
                self->demo_mode_ = -1;
                self->demo_seq_ = self->demo_seq_ + 1;          /* 作废所有还在等待的演示任务 */
                /* 先按真实传感器算目标状态，再静默复位。
                   原来这里用演示期间的 fan_on_ 复原 CH1，烟雾演示收尾时 CH1 还挂着"开"，
                   四路不是全关，「全部关闭」要么被安全校验跳过、要么只喊半句「你好小宝」。 */
                self->manual_fan_until_ms_ = 0;   /* 释放演示时的风扇手动锁 */
                /* 真火焰还在时无论如何不能开排风（硬约束）；阈值统一用 AIR_FAN_ON_LEVEL，别再硬编码 60 */
                const bool fan_should = !self->flame_detected_ &&
                                        (self->air_bad_ || self->air_level_ >= AIR_FAN_ON_LEVEL);
                const bool target[4] = {fan_should, self->flame_detected_, self->water_high_, false};
                self->SetFan(fan_should, true);
                /* SetFan(manual=true) 会把手动锁重新续 2 分钟，收尾这里清掉，
                   否则每场演示后自动排风都会哑火 2 分钟（上面那句"释放"才真正生效） */
                self->manual_fan_until_ms_ = 0;
                for (int i = 0; i < 4; ++i) {
                    self->RelaySet(i + 1, target[i], true);
                }
                /* 真实传感器还在触发（真着火/真积水/空气仍超标）时保持报警，别收尾把它静默关掉；
                   演示剧情本身撑起来的报警在下一行正常关。 */
                const bool real_alarm = self->flame_detected_ || self->water_high_ ||
                                        self->air_bad_ || self->rain_detected_;
                if (!real_alarm) {
                    self->SetAlarm(false);        /* 蜂鸣器/报警状态复位（CH4 已是关，不会重复播报） */
                }
                /* 演示中被声学桥打开过、现在必须断开的通道，要在离线板上真正收到命令：
                   - 四路现在全关 → 一条「全部关闭」收尾；
                   - 有真实传感器要求保持开启 → 只补发需要关的那几路的独立命令词。
                   场景 1（正常）本来就没开过东西，不播。 */
                const int carried = self->carried_close_mask_;
                int need_close = 0;
                for (int i = 0; i < 4; ++i) {
                    if ((before[i] || (carried & (1 << i))) && !target[i]) need_close++;
                }
                bool all_off_now = true;
                for (int i = 0; i < 4; ++i) {
                    if (target[i]) { all_off_now = false; break; }
                }
                if (need_close > 0) {
                    if (all_off_now) {
                        self->SayAllClose();
                    } else {
                        /* 有真实传感器要求某路保持开：只补发要关的那几路，而且必须串行，
                           两路同时喊会互抢唯一语音通道，后一条重试耗尽就丢了。 */
                        int mask = 0;
                        for (int i = 0; i < 4; ++i) {
                            if ((before[i] || (carried & (1 << i))) && !target[i]) mask |= (1 << i);
                        }
                        self->VoiceCloseChannels(mask);
                    }
                }
                /* 收尾该喊的都喊完了：carried 只服务于本场收尾，别留到下一场（否则下次 s1
                   收尾会因为上一场的残位又冒一句「全部关闭」）。 */
                self->carried_close_mask_ = 0;
                self->auto_last_mode_ = -1;
                self->PublishSensorState();   /* 立即上报，否则小程序要等 30 秒保活才看到排风/继电器复位 */
                ESP_LOGI(TAG, "演示结束，继电器/排风已回到真实状态");
            }
            const bool flame = self->flame_detected_ || gpio_get_level(FLAME_SENSOR_GPIO) == 0;
            const bool air_bad = self->air_bad_;
            const int air_level = self->air_level_;
            const int temp = self->dht_temp_;
            const bool present = self->radar_present_;
            int mode = 4; /* 4=正常 */
            if (flame || air_bad) mode = 0;
            else if (air_level >= AIR_FAN_ON_LEVEL) mode = 1;
            else if (temp >= 30 && temp > 0) mode = 2;
            else if (self->water_high_) mode = 5;   /* 水位过高 */
            else if (!present) mode = 3;
            if (mode == self->auto_last_mode_) continue;
            const bool first_run = (self->auto_last_mode_ == -1);
            self->auto_last_mode_ = mode;

            const char* emotion = "happy";
            std::string text = "环境正常";
            switch (mode) {
                case 0: emotion = "surprised"; text = "检测到异常"; break;
                case 1:
                    emotion = "confused"; text = "空气变差，已开启排风";
                    if (!self->fan_on_ && !self->flame_detected_) {
                        self->SetFan(true, true);
                        self->RelaySet(1, true);   /* 双风扇 */
                    }
                    break;
                case 2:
                    emotion = "tired"; text = "温度偏高，已开启排风";
                    if (!self->fan_on_ && !self->flame_detected_) {
                        self->SetFan(true, true);
                        self->RelaySet(1, true);   /* 双风扇 */
                    }
                    break;
                case 5: emotion = "surprised"; text = "检测到积水 " + std::to_string(self->water_level_) + "%"; break;
                case 3: emotion = "sleepy"; text = "无人，待机"; break;
                default: emotion = "happy"; text = "环境正常"; break;
            }
            /* 排风只由 SensorTask 管（有 60/40 滞回 + 手动操作后 10 分钟屏蔽）。
               这个任务只负责表情/字幕/语音，避免两套逻辑抢同一个执行器：
               否则手动在小程序开风扇会被这里 2 秒内关掉，阈值附近也会抖振。 */
            ESP_LOGI(TAG, "自主闭环：mode=%d emotion=%s（排风由传感器任务负责）", mode, emotion);
            auto& app = Application::GetInstance();
            app.Schedule([self, emotion, text]() {
                if (self->display_ != nullptr) {
                    self->display_->SetEmotion(emotion);
                    self->display_->SetChatMessage("assistant", text.c_str());
                }
            });
            // 主动播报：第一次上电只显示不播，避免和开机问候重叠
            if (!first_run) {
                std::string_view status_clip = Lang::Sounds::OGG_AUTO_NORMAL;
                switch (mode) {
                    case 0: status_clip = Lang::Sounds::OGG_AUTO_CRITICAL; break;
                    case 1: status_clip = Lang::Sounds::OGG_AUTO_AIR; break;
                    case 2: status_clip = Lang::Sounds::OGG_AUTO_HOT; break;
                    case 3: status_clip = Lang::Sounds::OGG_AUTO_IDLE; break;
                    case 5: status_clip = Lang::Sounds::OGG_AUTO_CRITICAL; break;
                    default: break;
                }
                self->PlayStatusVoiceDeferred(std::string(status_clip));
            }
        }
    }

    static void SensorTask(void* arg) {
        auto* self = static_cast<atk_dnesp32s3m_wifi*>(arg);
        while (true) {
            /* 火焰传感器 DO：有火焰时输出低电平；开机前 3 秒等电平稳定，不判定 */
            const int64_t now_ms = esp_timer_get_time() / 1000;
            bool flame_raw = gpio_get_level(FLAME_SENSOR_GPIO) == 0;
            if (self->boot_at_ms_ != 0 && now_ms - self->boot_at_ms_ < 3000) flame_raw = false;
            /* 300ms 去抖：打火机火苗抖动、环境红外都会让 DO 瞬时跳变，
               连续 3 次（3×100ms 采样）低电平才认定"有火焰"，避免反复开关 CH2/CH4 */
            if (flame_raw) {
                if (self->flame_hits_ < 1000) self->flame_hits_++;
            } else {
                self->flame_hits_ = 0;
            }
            const bool flame = self->flame_hits_ >= 3;

            if (flame) {
                if (!self->flame_detected_) {
                    self->flame_detected_ = true;
                    ESP_LOGI(TAG, "火焰传感器：检测到火焰");
                    /* 明火时通风会助燃：顶部排风 + CH1 第二风扇都要停（CH1 在离线板上，只能靠语音关） */
                    if (self->fan_on_ || self->relay_ch_state_[0]) {
                        self->SetFan(false, true);
                        if (self->relay_ch_state_[0]) self->RelaySet(1, false);
                        ESP_LOGW(TAG, "火焰触发：已关闭排风（切断助燃）");
                    }
                    self->RelaySet(2, true);    /* CH2 灭火装置 */
                    self->TriggerAlarm("flame", FLAME_ALARM_PULSE_MS);
                }
                /* 火焰还在，持续续期，避免火苗抖动导致报警断断续续 */
                {
                    const int64_t until_ms = now_ms + FLAME_ALARM_PULSE_MS;
                    if (until_ms > self->alarm_hold_until_ms_) self->alarm_hold_until_ms_ = until_ms;
                }
                /* 明火期间持续压制排风：无论谁开的，都关掉（含 CH1 第二风扇） */
                if (self->fan_on_ || self->relay_ch_state_[0]) {
                    self->SetFan(false, true);
                    if (self->relay_ch_state_[0]) self->RelaySet(1, false);
                    ESP_LOGW(TAG, "明火持续：强制关闭排风（防止手动/自动送风助燃）");
                }
            } else if (self->flame_detected_ && now_ms >= self->alarm_hold_until_ms_) {
                self->flame_detected_ = false;
                self->RelaySet(2, false);   /* CH2 停灭火 */
                ESP_LOGI(TAG, "火焰传感器：无火焰");
            }

            /* 积水检测（MH-RD 电阻式水浸板）：
               30% 覆盖就报，15% 恢复；连续 3 次超阈才算，滤掉抖动和偶发水滴。 */
            const int water = self->water_level_;
            if (!self->water_sensor_ok_) {
                /* 传感器异常：不报警、不吸合排水，避免误动作 */
                if (self->water_high_) {
                    self->water_high_ = false;
                    self->water_hits_ = 0;
                    self->RelaySet(3, false);
                }
            } else if (water >= WATER_ALARM_PCT) {
                if (self->water_hits_ < 100) self->water_hits_++;
            } else if (water <= WATER_CLEAR_PCT) {
                self->water_hits_ = 0;
            }
            if (!self->water_high_ && self->water_hits_ >= WATER_CONFIRM_N) {
                self->water_high_ = true;
                self->RelaySet(3, true);    /* CH3 排水 */
                self->TriggerAlarm("water", FLAME_ALARM_PULSE_MS);
                ESP_LOGW(TAG, "积水检测：感应板覆盖 %d%%，触发报警", water);
            } else if (self->water_high_ && water <= WATER_CLEAR_PCT) {
                self->water_high_ = false;
                self->water_hits_ = 0;
                self->RelaySet(3, false);   /* CH3 停排水 */
                ESP_LOGI(TAG, "积水检测：已恢复 %d%%", water);
            }

            /* 兜底：报警持续 90 秒还没关（自动化状态卡住/演示异常退出），强制关掉，
               避免"一直在响"这种最影响现场体验的情况 */
            if (self->alarm_on_ && self->alarm_started_ms_ > 0 &&
                now_ms - self->alarm_started_ms_ > 90000) {
                const bool real_trigger = self->flame_detected_ || self->water_high_ ||
                                          self->air_bad_ || self->rain_detected_;
                if (real_trigger) {
                    /* 真实火情/积水/空气仍超标：兜底不能替人关报警，续期继续响 */
                    self->alarm_started_ms_ = now_ms;
                    ESP_LOGW(TAG, "报警已超过 90 秒但真实传感器仍在触发，继续报警");
                } else {
                    ESP_LOGW(TAG, "报警持续超过 90 秒，强制关闭（兜底保护）");
                    self->SetAlarm(false);
                }
            }

            /* 火焰没了、空气正常、水位正常、也没人远程触发，到点就关。
               demo_mode_ >= 0 说明演示刚到期、Autopilot 还没做收尾，让它统一关（只播一次"全部关闭"） */
            if (!self->DemoActive() && self->demo_mode_ < 0 &&
                !self->flame_detected_ && !self->air_bad_ && !self->rain_detected_ &&
                !self->water_high_ &&
                self->alarm_on_ && now_ms >= self->alarm_hold_until_ms_) {
                self->SetAlarm(false);
            }

            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }

    /* 触发一次报警：开声光、计数、上报事件；duration_ms 后自动关（火焰/远程都走这里） */
    void TriggerAlarm(const char* source, int duration_ms) {
        const int64_t now_ms = esp_timer_get_time() / 1000;
        alarm_count_++;
        const int64_t until_ms = now_ms + duration_ms;
        if (until_ms > alarm_hold_until_ms_) alarm_hold_until_ms_ = until_ms;
        if (!alarm_on_) alarm_started_ms_ = now_ms;
        {
            /* 报警计数最多 60 秒落盘一次：原来每次报警都写 NVS，
               在 100ms 任务里做 flash 写会阻塞、也浪费寿命 */
            static int64_t last_count_save_ms = 0;
            if (now_ms - last_count_save_ms >= 60000) {
                last_count_save_ms = now_ms;
                Settings alarm_settings("alarm", true);
                alarm_settings.SetInt("count", alarm_count_);
            }
        }
        if (!alarm_on_) {
            SetAlarm(true);
        }
        ESP_LOGW(TAG, "报警触发：%s，第 %d 次", source != nullptr ? source : "unknown", alarm_count_);
        bemfa_alarm_.PublishEvent(alarm_count_, source);
    }

    bool DemoActive() const
    {
        return demo_mode_ >= 0 && (esp_timer_get_time() / 1000) < demo_until_ms_;
    }

    /* 一键演示：强制进入某类场景 12 秒，不依赖真实传感器触发。
       现场不用打火机/吹气/浇水，评委想看哪一幕点哪一幕。 */
    /* 积水演示的后续动作：先让蜂鸣器响 2 秒，静音后再排水+语音联动，
       避免"说话的时候蜂鸣器还在叫"把语音盖住。
       注意：这个任务不持有 this 之外的东西，演示中再次触发会被 demo_mode_ 覆盖，不影响安全。 */
    struct DemoWaterCtx { atk_dnesp32s3m_wifi* self; };

    /* 演示用：等"你好小宝 → 打开X路"说完，再响警报（避免说话时被蜂鸣器盖住）。
       带演示序号：快速连点其他场景时，旧任务立即作废，不会在新场景里乱响。 */
    struct DemoAlarmCtx { atk_dnesp32s3m_wifi* self; int seq; bool with_lamp; };

    static void DemoAlarmAfterVoice(void* arg)
    {
        auto* ctx = static_cast<DemoAlarmCtx*>(arg);
        auto* self = ctx->self;
        /* 6.3 秒：等场景开头的声学桥（5.5 秒占用窗口）结束就响，比原来的 7 秒早 0.7 秒；
           第四路演示的「打开第四路」能早说完，收尾「全部关闭」不会被它挡住。 */
        for (int i = 0; i < 63; i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
            if (self->demo_seq_ != ctx->seq || self->demo_mode_ < 0) {
                delete ctx; vTaskDelete(nullptr); return;  /* 场景已切换 -> 作废 */
            }
        }
        if (self->demo_seq_ != ctx->seq) { delete ctx; vTaskDelete(nullptr); return; }
        self->SetAlarm(true, ctx->with_lamp);   /* 一直响到场景结束；关闭由演示复位统一处理 */
        delete ctx;
        vTaskDelete(nullptr);
    }

    void PlayDemoScene(int scene)
    {
        /* 先把"正在演示"的标记切到新场景，再动继电器：
           否则上一场刚到期时，AutopilotTask 可能正在做收尾复位，和新场景的置位打架。 */
        demo_mode_ = scene;
        demo_until_ms_ = esp_timer_get_time() / 1000 + kDemoDurationMs;
        auto_last_mode_ = -1;   /* 演示结束后让状态机重新评估一次 */
        demo_seq_ = demo_seq_ + 1;   /* 让上一个场景残留的延迟任务作废 */
        const int seq = demo_seq_;
        /* 真实传感器还在触发（比如真着火/真积水）时绝不掐掉报警，只复位演示撑起来的部分；
           演示场景自己到点会再调 SetAlarm(true)，蜂鸣器不会因为进演示而停。 */
        const bool real_alarm = flame_detected_ || water_high_ || air_bad_ || rain_detected_;
        if (!real_alarm) {
            /* CH4 先静默归位，避免上一场烟雾演示留下的灯在切场景时被 SetAlarm 喊一句「关闭第四路」，
               那会占住语音通道 6 秒、把新场景的「打开第X路」挤掉 */
            RelaySet(4, false, true);
            SetAlarm(false);
        }
        RelaySet(1, false, true);   /* 静默重置：不播"关闭一路" */
        RelaySet(2, false, true);   /* 静默重置：不播"关闭二路" */
        RelaySet(3, false, true);   /* 静默重置：窗口先归位，否则第二次烟雾演示会被"状态没变"挡住 */
        ESP_LOGI(TAG, "▶ 演示场景 %d 开始（%d 秒）", scene, kDemoDurationMs / 1000);

        const char* emotion = "happy";
        std::string text = "环境正常";
        std::string_view sound = Lang::Sounds::OGG_AUTO_NORMAL;
        switch (scene) {
            case 2:   /* 空气差：感知板风扇 + 离线板第二台风扇（双风扇）一起转 */
                emotion = "confused"; text = "空气变差，已开启双排风";
                sound = Lang::Sounds::OGG_AUTO_AIR;
                SetFan(true, true);
                RelaySet(1, true);            /* 第二个风扇 +「你好小宝→打开第一路」 */
                break;
            case 3:   /* 积水：CH3 排水 + 「你好小宝→打开第三路」，说完再响警报 */
                emotion = "surprised"; text = "检测到积水，已开启排水";
                sound = std::string_view();
                RelaySet(3, true);            /* 排水 + 触发声学指令 */
                xTaskCreate(DemoAlarmAfterVoice, "demo_alarm3", 3072,
                            new DemoAlarmCtx{this, seq, false}, 2, nullptr);
                break;
            case 4:   /* 火焰：关排风 + CH2 灭火 +「打开第二路」，说完再响警报 */
                emotion = "surprised"; text = "检测到火焰，已关闭排风并启动灭火";
                sound = std::string_view();
                SetFan(false, true);          /* 明火场景必须关排风：通风=送氧助燃 */
                RelaySet(2, true);            /* 灭火装置 + 触发声学指令 */
                xTaskCreate(DemoAlarmAfterVoice, "demo_alarm4", 3072,
                            new DemoAlarmCtx{this, seq, false}, 2, nullptr);
                break;
            case 5:   /* 烟雾：开排风（排烟，不是吹火）+ 双风扇，说完再响警报 */
                emotion = "surprised"; text = "检测到烟雾，已开启排烟";
                sound = std::string_view();
                SetFan(true, true);                     /* 感知板顶部排风排烟 */
                RelaySet(1, true);                      /* 第二个风扇 +「你好小宝→打开第一路」 */
                xTaskCreate(DemoAlarmAfterVoice, "demo_alarm5", 3072,
                            new DemoAlarmCtx{this, seq, true}, 2, nullptr);
                break;
            default:  /* 正常：关掉演示带起来的执行器 */
                SetFan(false, true);
                RelaySet(1, false, true);
                RelaySet(2, false, true);
                RelaySet(3, false, true);
                if (!real_alarm) {
                    RelaySet(4, false, true);
                    SetAlarm(false);
                }
                break;
        }
        Application::GetInstance().Schedule([this, emotion, text, sound]() {
            if (display_ != nullptr) {
                display_->SetEmotion(emotion);
                display_->SetChatMessage("assistant", text.c_str());
            }
            if (!sound.empty()) PlayStatusVoiceDeferred(std::string(sound));
        });
        PublishSensorState();
    }

    /* 依次播放全部预录语音（6 段）：给现场验收/演示用，不依赖电脑和网络 */
    void PlayAllPreRecorded()
    {
        if (voice_all_running_) {
            ESP_LOGW(TAG, "预录语音连播已在播放，忽略本次");
            return;
        }
        if (!VoiceReserve(45000)) {
            ESP_LOGW(TAG, "语音通道占用中，稍后再试连播");
            return;
        }
        voice_all_running_ = true;
        xTaskCreate([](void* arg) {
            auto* self = static_cast<atk_dnesp32s3m_wifi*>(arg);
            const std::string_view clips[] = {
                Lang::Sounds::OGG_DEMO,
                Lang::Sounds::OGG_AUTO_NORMAL,
                Lang::Sounds::OGG_AUTO_AIR,
                Lang::Sounds::OGG_AUTO_HOT,
                Lang::Sounds::OGG_AUTO_IDLE,
                Lang::Sounds::OGG_AUTO_CRITICAL,
            };
            const char* names[] = {"开场", "环境正常", "空气异常", "温度偏高", "无人待机", "检测到异常"};
            ESP_LOGI(TAG, "开始连播 %d 段预录语音", (int)(sizeof(clips) / sizeof(clips[0])));
            for (size_t i = 0; i < sizeof(clips) / sizeof(clips[0]); i++) {
                ESP_LOGI(TAG, "连播 %d/%d：%s", (int)i + 1,
                         (int)(sizeof(clips) / sizeof(clips[0])), names[i]);
                Application::GetInstance().PlaySound(clips[i]);
                /* 等这一段真正播完再放下一段（原来固定 1.5 秒，一段 5.5 秒，队列会堆积） */
                vTaskDelay(pdMS_TO_TICKS(800));
                for (int w = 0; w < 120; w++) {
                    if (Application::GetInstance().GetAudioService().IsIdle()) break;
                    vTaskDelay(pdMS_TO_TICKS(100));
                }
                vTaskDelay(pdMS_TO_TICKS(300));
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
            self->voice_all_running_ = false;
            ESP_LOGI(TAG, "预录语音连播结束");
            vTaskDelete(nullptr);
        }, "play_all_voice", 4096, this, 2, nullptr);
    }

    void PublishSensorState(bool force = false) {
        /* 统一节流：状态变化再多，MQTT 最多 1 秒一条；被挡下的记下来由 SensorTask 补发 */
        const int64_t pub_now_ms = esp_timer_get_time() / 1000;
        if (!force && pub_now_ms - last_pub_send_ms_ < kSensorPubMinIntervalMs) {
            pub_pending_ = true;
            return;
        }
        last_pub_send_ms_ = pub_now_ms;
        pub_pending_ = false;
        const bool flame = gpio_get_level(FLAME_SENSOR_GPIO) == 0;
        /* 水浸数字量（RAIN_SENSOR_GPIO）只走本地告警路径，不进 data 报文：
           云端 DEVICE_SENSOR_META 本来就会把 water 键的传感器隐藏掉，
           以前这里算了一个 water 变量却没用，属于死代码，已删除。 */
        char payload[128];   /* 巴法云单条消息上限 128 字节，写死在这里 */
        int len = snprintf(payload, sizeof(payload),
                 "{\"flame\":%s,\"air_quality\":%s,"
                 "\"water_level\":%d,\"air_level\":%d,\"presence\":%s,"
                 "\"distance\":%d,\"fan_on\":%s}",
                 flame ? "true" : "false", air_bad_ ? "true" : "false",
                 water_level_, air_level_, radar_present_ ? "true" : "false",
                 radar_distance_cm_, fan_on_ ? "true" : "false");
        if (len < 0 || len >= (int)sizeof(payload)) {
            /* 超长不能发，半截 JSON 会让云函数解析失败；先丢掉 distance 再试一次 */
            len = snprintf(payload, sizeof(payload),
                     "{\"flame\":%s,\"air_quality\":%s,"
                     "\"water_level\":%d,\"air_level\":%d,\"presence\":%s,\"fan_on\":%s}",
                     flame ? "true" : "false", air_bad_ ? "true" : "false",
                     water_level_, air_level_, radar_present_ ? "true" : "false",
                     fan_on_ ? "true" : "false");
            ESP_LOGW(TAG, "上报报文超过 128 字节，已去掉 distance（len=%d）", len);
        }
        if (len < 0 || len >= (int)sizeof(payload)) {
            ESP_LOGE(TAG, "上报报文仍然超长，放弃本次上报");
            return;
        }
        bemfa_alarm_.PublishData(payload);
    }

    static void AirTask(void* arg) {
        auto* self = static_cast<atk_dnesp32s3m_wifi*>(arg);
        int64_t last_pub_ms = -100000;
        bool last_flame = false;
        while (true) {
            /* 空气质量模块 DO：超标时低电平 */
            const bool bad = gpio_get_level(AIR_QUALITY_GPIO) == 0;
            const int64_t now_ms = esp_timer_get_time() / 1000;
            bool changed = false;
            if (bad) {
                if (!self->air_bad_) {
                    self->air_bad_ = true;
                    changed = true;
                    ESP_LOGI(TAG, "空气质量：超标");
                    self->TriggerAlarm("air", 3000);
                }
                if (now_ms + 3000 > self->alarm_hold_until_ms_) {
                    self->alarm_hold_until_ms_ = now_ms + 3000;   /* 只延长，不缩短手动「响」的保持时间 */
                }
            } else if (self->air_bad_) {
                self->air_bad_ = false;
                changed = true;
                ESP_LOGI(TAG, "空气质量：正常");
            }

            /* 空气质量指数：GPIO10 ADC 每 200ms 采一次，变化 ≥2 立即上报 */
            const int air_level = self->ReadAirLevel();
            const bool air_level_changed = self->last_air_level_ < 0 ||
                                           abs(air_level - self->last_air_level_) >= 4;
            if (air_level_changed) {
                self->last_air_level_ = air_level;
                ESP_LOGI(TAG, "空气质量指数：raw=%d level=%d", self->air_raw_, air_level);
            }
            /* 每 10 秒打一次原始值：现场标定/漂移判断用（原来只在变化时打，平滑后几乎看不到） */
            {
                static int64_t last_air_log_ms = 0;
                if (now_ms - last_air_log_ms >= 10000) {
                    last_air_log_ms = now_ms;
                    ESP_LOGI(TAG, "空气质量原始值 raw=%d level=%d", self->air_raw_, air_level);
                }
            }

            /* 自动排风（2026-11-25 调整）：
               - DO 超标（air_bad_）→ 立即开排风，不等 AO 指数
               - AO 指数 ≥ AIR_FAN_ON_LEVEL 持续 3 秒 → 开
               - ≤ AIR_FAN_OFF_LEVEL → 关（滞回）
               - 手动操作后 2 分钟内不自动干预 */
            if (now_ms >= self->manual_fan_until_ms_) {
                /* 明火时绝不开排风：火会让空气指数飙高，绝不能因此送风助燃 */
                if (self->air_bad_ && !self->fan_on_ && !self->flame_detected_) {
                    ESP_LOGI(TAG, "空气质量 DO 超标，立即开双风扇");
                    self->SetFan(true);
                    self->RelaySet(1, true);   /* 离线板第二个风扇（声学指令） */
                    self->PublishSensorState();
                    self->air_high_since_ms_ = 0;
                } else if (air_level >= AIR_FAN_ON_LEVEL && !self->flame_detected_) {
                    if (self->air_high_since_ms_ == 0) {
                        self->air_high_since_ms_ = now_ms;
                    } else if (now_ms - self->air_high_since_ms_ >= AIR_FAN_CONFIRM_MS && !self->fan_on_) {
                        ESP_LOGI(TAG, "空气质量 %d（阈值 %d），自动开双风扇", air_level, AIR_FAN_ON_LEVEL);
                        self->SetFan(true);
                        self->RelaySet(1, true);   /* 第二个风扇跟着转 */
                        self->PublishSensorState();
                    }
                } else {
                    self->air_high_since_ms_ = 0;
                    if (air_level <= AIR_FAN_OFF_LEVEL && self->fan_on_) {
                        ESP_LOGI(TAG, "空气质量 %d，自动关排风", air_level);
                        self->SetFan(false);
                        self->RelaySet(1, false);  /* 第二个风扇一起关 */
                        self->PublishSensorState();
                    }
                }
            }

            /* 水位：GPIO9 ADC 每 200ms 采一次，变化 ≥2% 立即上报 */
            const int water_pct = self->ReadWaterLevel();
            const bool water_changed = self->last_water_pct_ < 0 ||
                                       abs(water_pct - self->last_water_pct_) >= 2;
            if (water_changed) {
                self->last_water_pct_ = water_pct;
                ESP_LOGI(TAG, "水位：raw=%d pct=%d%%", self->water_raw_, water_pct);
            }

            /* 每 5 秒打一次水位原始值：现场判断传感器有没有接上（干=4095，未接=0） */
            {
                static int64_t last_water_log_ms = 0;
                if (now_ms - last_water_log_ms >= 5000) {
                    last_water_log_ms = now_ms;
                    ESP_LOGI(TAG, "水位原始值 raw=%d pct=%d 接好=%s",
                             self->water_raw_, self->water_level_,
                             self->water_sensor_ok_ ? "是" : "否");
                }
            }

            /* 火焰/空气/水位/人体任一变化立即上报；否则每 30 秒保活一次 */
            const bool flame = gpio_get_level(FLAME_SENSOR_GPIO) == 0;
            if (changed || flame != last_flame || water_changed || air_level_changed ||
                now_ms - last_pub_ms >= 30000) {
                last_flame = flame;
                last_pub_ms = now_ms;
                self->PublishSensorState();
            }

            /* 被节流挡下的上报在这里补发：状态变化最多滞后 1 秒，不会丢 */
            if (self->pub_pending_ &&
                now_ms - self->last_pub_send_ms_ >= kSensorPubMinIntervalMs) {
                self->PublishSensorState(true);
            }

            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }

    static void RainTask(void* arg) {
        auto* self = static_cast<atk_dnesp32s3m_wifi*>(arg);
        while (true) {
            /* 雨滴传感器 DO：有雨水时低电平 */
            const bool rain = gpio_get_level(RAIN_SENSOR_GPIO) == 0;
            const int64_t now_ms = esp_timer_get_time() / 1000;
            if (rain) {
                if (!self->rain_detected_) {
                    self->rain_detected_ = true;
                    ESP_LOGI(TAG, "雨滴传感器：检测到雨水");
                    self->TriggerAlarm("rain", 3000);
                }
                if (now_ms + 3000 > self->alarm_hold_until_ms_) {
                    self->alarm_hold_until_ms_ = now_ms + 3000;   /* 只延长，不缩短手动「响」的保持时间 */
                }
            } else if (self->rain_detected_) {
                self->rain_detected_ = false;
                ESP_LOGI(TAG, "雨滴传感器：干燥");
            }
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }

    void InitializeDht11() {
        gpio_config_t cfg = {};
        cfg.pin_bit_mask = 1ULL << DHT11_GPIO;
        cfg.mode = GPIO_MODE_INPUT_OUTPUT_OD;
        cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        cfg.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&cfg);
        gpio_set_level(DHT11_GPIO, 1);
    }

    bool Dht11Read(int* temperature, int* humidity) {
        gpio_set_direction(DHT11_GPIO, GPIO_MODE_OUTPUT_OD);
        gpio_set_level(DHT11_GPIO, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_set_level(DHT11_GPIO, 1);
        gpio_set_direction(DHT11_GPIO, GPIO_MODE_INPUT);

        int64_t t0 = esp_timer_get_time();
        while (gpio_get_level(DHT11_GPIO) == 1) {
            if (esp_timer_get_time() - t0 > 300) return false;
        }
        t0 = esp_timer_get_time();
        while (gpio_get_level(DHT11_GPIO) == 0) {
            if (esp_timer_get_time() - t0 > 300) return false;
        }
        t0 = esp_timer_get_time();
        while (gpio_get_level(DHT11_GPIO) == 1) {
            if (esp_timer_get_time() - t0 > 300) return false;
        }

        uint8_t data[5] = {0};
        for (int i = 0; i < 40; i++) {
            t0 = esp_timer_get_time();
            while (gpio_get_level(DHT11_GPIO) == 0) {
                if (esp_timer_get_time() - t0 > 120) return false;
            }
            t0 = esp_timer_get_time();
            while (gpio_get_level(DHT11_GPIO) == 1) {
                if (esp_timer_get_time() - t0 > 120) return false;
            }
            const int high_us = (int)(esp_timer_get_time() - t0);
            data[i / 8] <<= 1;
            if (high_us > 40) data[i / 8] |= 1;
        }
        const uint8_t sum = data[0] + data[1] + data[2] + data[3];
        if (sum != data[4]) return false;
        *humidity = data[0];
        *temperature = data[2];
        return true;
    }

    int ReadSmokeLevel() {
        if (water_adc_ == nullptr) return smoke_level_;
        int raw = 0;
        if (adc_oneshot_read(water_adc_, ADC_CHANNEL_0, &raw) != ESP_OK) {
            return smoke_level_;
        }
        int level = raw * 100 / 4095;
        if (level < 0) level = 0;
        if (level > 100) level = 100;
        smoke_level_ = level;
        return level;
    }

    static void EnvTask(void* arg) {
        auto* self = static_cast<atk_dnesp32s3m_wifi*>(arg);
        int last_t = -1000, last_h = -1000, last_s = -1000;
        int64_t last_pub_ms = 0;
        while (true) {
            int t = 0, h = 0;
            if (self->Dht11Read(&t, &h)) {
                self->dht_temp_ = t;
                self->dht_hum_ = h;
                self->dht_ok_ = true;
            }
            const int smoke = self->ReadSmokeLevel();
            const int64_t now_ms = esp_timer_get_time() / 1000;
            const bool changed = self->dht_temp_ != last_t || self->dht_hum_ != last_h ||
                                 abs(smoke - last_s) >= 5;
            /* 每 30 秒保活上报一次：小程序把"90 秒内没有新上报"判为离线，
               以前只在数值变化时发，温湿度稳定时就会显示离线 */
            const bool keepalive = self->dht_ok_ && (last_pub_ms == 0 || now_ms - last_pub_ms >= 30000);
            if (self->dht_ok_ && (keepalive || (changed && (last_s < 0 || now_ms - last_pub_ms >= 5000 ||
                                          abs(smoke - last_s) >= 10)))) {
                last_t = self->dht_temp_;
                last_h = self->dht_hum_;
                last_s = smoke;
                last_pub_ms = now_ms;
                char payload[80];
                snprintf(payload, sizeof(payload), "{\"t\":%d,\"h\":%d,\"s\":%d,\"a\":%d}",
                         last_t, last_h, last_s, last_s >= SMOKE_ALARM_LEVEL ? 1 : 0);
                self->bemfa_alarm_.PublishEnv(payload);
                ESP_LOGI(TAG, "环境：温度 %dC 湿度 %d%% 烟雾 %d", last_t, last_h, last_s);
            }
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }

    void InitializeRadarUart() {
        uart_config_t cfg = {};
        cfg.baud_rate = LD2410_BAUD;
        cfg.data_bits = UART_DATA_8_BITS;
        cfg.parity = UART_PARITY_DISABLE;
        cfg.stop_bits = UART_STOP_BITS_1;
        cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        cfg.source_clk = UART_SCLK_DEFAULT;
        const uart_port_t port = (uart_port_t)LD2410_UART_PORT;
        uart_driver_install(port, 1024, 0, 0, nullptr, 0);
        uart_param_config(port, &cfg);
        uart_set_pin(port, LD2410_TX_PIN, LD2410_RX_PIN,
                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        ESP_LOGI(TAG, "LD2410D UART%d 已启动：TX=%d RX=%d %d 8N1", LD2410_UART_PORT,
                 (int)LD2410_TX_PIN, (int)LD2410_RX_PIN, LD2410_BAUD);
    }

    void HandleRadarLine(const char* line) {
        if (strncmp(line, "distance:", 9) == 0) {
            int cm = atoi(line + 9);
            if (cm < 0) cm = 0;
            const bool was_present = radar_present_;
            radar_present_ = true;
            radar_off_since_ms_ = 0;
            radar_distance_cm_ = cm;
            const int64_t now_ms = esp_timer_get_time() / 1000;
            /* 距离抖动（人坐着微动）不值得每条都发：常规 3 秒一条，位移 ≥15cm 才提前到 1 秒 */
            const bool big_change = last_radar_pub_cm_ < 0 || abs(cm - last_radar_pub_cm_) >= 15;
            if (!was_present || now_ms - last_radar_pub_ms_ >= 3000 ||
                (big_change && now_ms - last_radar_pub_ms_ >= 1000)) {
                last_radar_pub_ms_ = now_ms;
                last_radar_pub_cm_ = cm;
                ESP_LOGI(TAG, "人体存在：有人，距离 %d cm", cm);
                PublishSensorState();
            }
        } else if (strcmp(line, "OFF") == 0) {
            /* 雷达单次 OFF 不立刻判无人：人走出雷达/短暂遮挡都会误触发，
               这里先记开始时间，连续 30 秒没再看到人才真正切到无人。 */
            if (radar_present_ && radar_off_since_ms_ == 0) {
                radar_off_since_ms_ = esp_timer_get_time() / 1000;
                ESP_LOGI(TAG, "人体存在：雷达报无人，30 秒后确认");
            }
        }
    }

    static void RadarTask(void* arg) {
        auto* self = static_cast<atk_dnesp32s3m_wifi*>(arg);
        const uart_port_t port = (uart_port_t)LD2410_UART_PORT;
        uint8_t chunk[128];
        char line[64];
        size_t len = 0;
        while (true) {
            int n = uart_read_bytes(port, chunk, sizeof(chunk), pdMS_TO_TICKS(200));
            for (int i = 0; i < n; i++) {
                char c = (char)chunk[i];
                if (c == '\n') {
                    line[len] = 0;
                    if (len > 0) self->HandleRadarLine(line);
                    len = 0;
                } else if (c != '\r' && len < sizeof(line) - 1) {
                    line[len++] = c;
                }
            }
            /* 连续 30 秒没有“有人”数据，才真正进入无人 */
            if (self->radar_present_ && self->radar_off_since_ms_ != 0) {
                const int64_t now_ms = esp_timer_get_time() / 1000;
                if (now_ms - self->radar_off_since_ms_ >= 30000) {
                    self->radar_present_ = false;
                    self->radar_distance_cm_ = 0;
                    self->radar_off_since_ms_ = 0;
                    ESP_LOGI(TAG, "人体存在：连续 30 秒无人");
                    self->PublishSensorState();
                }
            }
        }
    }

    void InitializeWaterAdc() {
        adc_oneshot_unit_init_cfg_t init_cfg = {};
        init_cfg.unit_id = ADC_UNIT_1;
        if (adc_oneshot_new_unit(&init_cfg, &water_adc_) != ESP_OK) {
            ESP_LOGW(TAG, "水位 ADC 初始化失败");
            water_adc_ = nullptr;
            return;
        }
        adc_oneshot_chan_cfg_t chan_cfg = {};
        chan_cfg.atten = ADC_ATTEN_DB_12;       /* 0~3.3V 量程 */
        chan_cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
        adc_oneshot_config_channel(water_adc_, ADC_CHANNEL_8, &chan_cfg);
        adc_oneshot_config_channel(water_adc_, ADC_CHANNEL_9, &chan_cfg);
        adc_oneshot_config_channel(water_adc_, ADC_CHANNEL_0, &chan_cfg);
    }

    int ReadAirLevel() {
        if (water_adc_ == nullptr) {
            return air_level_;
        }
        int raw = 0;
        if (adc_oneshot_read(water_adc_, ADC_CHANNEL_9, &raw) != ESP_OK) {
            return air_level_;
        }
        /* 一阶低通：MQ-类模拟输出有 ±60 的抖动，直接算指数会让 level 每 200ms 跳 2~3 级，
           联动小程序趋势图抖动、也把 MQTT 刷爆。alpha≈0.25，约 1 秒平滑到位。 */
        if (air_raw_smooth_ < 0) {
            air_raw_smooth_ = raw;
        } else {
            air_raw_smooth_ = (air_raw_smooth_ * 3 + raw) / 4;
        }
        air_raw_ = air_raw_smooth_;
        const int span = AIR_QUALITY_RAW_POLLUTED - AIR_QUALITY_RAW_CLEAN;
        int pct = span != 0 ? (raw - AIR_QUALITY_RAW_CLEAN) * 100 / span : 0;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        air_level_ = pct;
        return pct;
    }

    int ReadWaterLevel() {
        if (water_adc_ == nullptr) {
            return water_level_;
        }
        int raw = 0;
        if (adc_oneshot_read(water_adc_, ADC_CHANNEL_8, &raw) != ESP_OK) {
            return water_level_;
        }
        water_raw_ = raw;
        /* 保护：干态约 4095、全浸约 862；raw 低于 500 说明 AO 悬空/接反/短路，
           不能当成"积水 100%"去报警，否则没接传感器时整机会一直叫。 */
        if (raw < 500) {
            if (water_sensor_ok_) ESP_LOGW(TAG, "水位传感器读数异常(raw=%d)，按未接处理", raw);
            water_sensor_ok_ = false;
            water_level_ = 0;
            return 0;
        }
        if (!water_sensor_ok_) ESP_LOGI(TAG, "水位传感器恢复(raw=%d)", raw);
        water_sensor_ok_ = true;
        const int span = WATER_LEVEL_RAW_DRY - WATER_LEVEL_RAW_WET;
        int pct = span != 0 ? (WATER_LEVEL_RAW_DRY - raw) * 100 / span : 0;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        water_level_ = pct;
        return pct;
    }

    /* 声光自检：翻 6 次，每次 400ms。有源蜂鸣器会"嘀嘀嘀"，
       无源会发嗒嗒声；完全无声就说明模块/线/供电有问题。 */
    void StartSoundSelfTest()
    {
        if (sound_selftest_running_) return;
        sound_selftest_running_ = true;
        xTaskCreate([](void* arg) {
            auto* self = static_cast<atk_dnesp32s3m_wifi*>(arg);
            ESP_LOGI(TAG, "声光自检开始（GPIO%d，低电平响=1）", SENSOR_SOUND_GPIO);
            for (int i = 0; i < 6; i++) {
                const int level = (i % 2 == 0) ? (SOUND_ACTIVE_HIGH ? 1 : 0)
                                               : (SOUND_ACTIVE_HIGH ? 0 : 1);
                gpio_set_level(SENSOR_SOUND_GPIO, level);
                ESP_LOGI(TAG, "自检 %d/6：GPIO%d=%d", i + 1, SENSOR_SOUND_GPIO, level);
                vTaskDelay(pdMS_TO_TICKS(400));
            }
            /* 自检期间如果报警是开着的，收尾必须恢复"响"，否则报警会静默到 90 秒兜底才恢复 */
            if (self->alarm_on_) {
                gpio_set_level(SENSOR_SOUND_GPIO, SOUND_ACTIVE_HIGH ? 1 : 0);
            } else {
                gpio_set_level(SENSOR_SOUND_GPIO, SOUND_ACTIVE_HIGH ? 0 : 1);
            }
            ESP_LOGI(TAG, "声光自检结束（报警%s）", self->alarm_on_ ? "仍在响" : "已静音");
            self->sound_selftest_running_ = false;
            vTaskDelete(nullptr);
        }, "sound_selftest", 4096, this, 2, nullptr);
    }

    /* with_lamp=false：只响蜂鸣器（声光报警模块自带灯），不联动离线板的 CH4 指示灯。
       火焰/积水这类"剧情演示"用 false——观众听到的通道要和剧情对得上（灭火=二路、排水=三路），
       不要再插一句"打开第四路"；真实报警和小程序「声光报警」仍默认联动 CH4。 */
    void SetAlarm(bool on, bool with_lamp = true) {
        if (on && !alarm_on_) {
            /* 记录报警起始时刻：演示场景直接调 SetAlarm 也要有，否则 90 秒兜底会立刻关掉 */
            alarm_started_ms_ = esp_timer_get_time() / 1000;
        }
        alarm_on_ = on;
        if (with_lamp) {
            /* CH4 指示灯跟随声光报警：离线板的灯只能靠声学桥点亮，所以这里必须播报
               「你好小宝 → 打开/关闭第四路」；播报失败会有 SayRelayCommand 的 2.5 秒×3 重试兜底 */
            RelaySet(4, on);
        }
        const int level = on ? (SOUND_ACTIVE_HIGH ? 1 : 0) : (SOUND_ACTIVE_HIGH ? 0 : 1);
        gpio_set_level(SENSOR_SOUND_GPIO, level);
        ESP_LOGI(TAG, "声光报警：%s（GPIO%d=%d%s）", on ? "打开" : "关闭",
                 SENSOR_SOUND_GPIO, level, with_lamp ? "" : "，本次不联动第四路");
    }

    void InitializeSensors() {
        {
            Settings alarm_settings("alarm", false);
            alarm_count_ = alarm_settings.GetInt("count", 0);
            ESP_LOGI(TAG, "历史报警次数：%d", alarm_count_);
        }

        boot_at_ms_ = esp_timer_get_time() / 1000;
        gpio_config_t out_cfg = {};
        out_cfg.pin_bit_mask = 1ULL << SENSOR_SOUND_GPIO;
        out_cfg.mode = GPIO_MODE_OUTPUT;
        out_cfg.pull_up_en = GPIO_PULLUP_DISABLE;
        out_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        out_cfg.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&out_cfg);
        gpio_set_level(SENSOR_SOUND_GPIO, SOUND_ACTIVE_HIGH ? 0 : 1); /* 默认关闭 */

        gpio_config_t in_cfg = {};
        in_cfg.pin_bit_mask = 1ULL << FLAME_SENSOR_GPIO;
        in_cfg.mode = GPIO_MODE_INPUT;
        /* 火焰模块：无火焰输出高、有火焰输出低。
           必须上拉：下拉会让悬空/上电瞬间被读成"有火焰"，一上电就误报环境异常。 */
        in_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        in_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        in_cfg.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&in_cfg);

        gpio_config_t air_cfg = {};
        air_cfg.pin_bit_mask = 1ULL << AIR_QUALITY_GPIO;
        air_cfg.mode = GPIO_MODE_INPUT;
        air_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        air_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        air_cfg.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&air_cfg);

        gpio_config_t rain_cfg = {};
        rain_cfg.pin_bit_mask = 1ULL << RAIN_SENSOR_GPIO;
        rain_cfg.mode = GPIO_MODE_INPUT;
        rain_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        rain_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        rain_cfg.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&rain_cfg);

        InitializeWaterAdc();
        InitializeDht11();
        InitializeRadarUart();
        xTaskCreate(EnvTask, "env", 3072, this, 2, nullptr);
        xTaskCreate(RadarTask, "radar", 3072, this, 2, nullptr);
        xTaskCreate(SensorTask, "flame", 3072, this, 2, nullptr);
        xTaskCreate(AirTask, "air", 3072, this, 2, nullptr);
        xTaskCreate(AutopilotTask, "autopilot", 4096, this, 1, nullptr);
#if RAIN_ALARM_ENABLE
        xTaskCreate(RainTask, "rain", 3072, this, 2, nullptr);
#endif
    }

    void SetFan(bool on, bool manual = false) {
        if (manual) {
            manual_fan_until_ms_ = esp_timer_get_time() / 1000 + MANUAL_FAN_LOCK_MS; /* 2 分钟内不自动干预 */
        }
        fan_on_ = on;
        const int level = on ? (FAN_ACTIVE_LOW ? 0 : 1) : (FAN_ACTIVE_LOW ? 1 : 0);
        gpio_set_level(FAN_GPIO, level);
        /* CH3 是独立通道，不再跟排风联动：排风只吹风，不指挥离线板开三路 */
        ESP_LOGI(TAG, "风扇：%s（GPIO%d=%d）", on ? "打开" : "关闭", FAN_GPIO, level);
    }

    void InitializeFan() {
        gpio_config_t cfg = {};
        cfg.pin_bit_mask = 1ULL << FAN_GPIO;
        cfg.mode = GPIO_MODE_OUTPUT;
        cfg.pull_up_en = GPIO_PULLUP_DISABLE;
        cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        cfg.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&cfg);
        gpio_set_level(FAN_GPIO, FAN_ACTIVE_LOW ? 1 : 0); /* 默认关闭 */
    }

    void RegisterFanTools() {
        auto& mcp = McpServer::GetInstance();
        mcp.AddTool(
            "self.fan.control",
            "打开或关闭风扇。当用户说“打开风扇 / 关掉风扇 / 吹一下”时调用。"
            "on = true 打开，false 关闭。",
            PropertyList({
                Property("on", kPropertyTypeBoolean, false),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                const bool on = properties["on"].value<bool>();
                if (on && flame_detected_) {
                    return std::string("检测到明火，不能打开排风（会助燃）。");
                }
                SetFan(on, true);
                RelaySet(1, on, true);   /* 第二台风扇跟顶部排风一起动（静默同步，不喊"第一路"） */
                PublishSensorState();
                return std::string(on ? "风扇已打开。" : "风扇已关闭。");
            });
    }

    void RegisterSensorTools() {
        auto& mcp = McpServer::GetInstance();

        // 给设备端 AI 一个“总览”工具：温度/湿度/烟雾/火焰/空气/水位/人体/距离/风扇
        mcp.AddTool(
            "self.sensor.get_all",
            "查询实验室当前所有传感器数据。当用户问“现在温度多少 / 湿度多少 / 烟雾大不大 / "
            "有人吗 / 距离多远 / 水位多少 / 空气怎么样 / 实验室现在什么情况”时调用本工具，"
            "它会一次返回温度、湿度、烟雾、火焰、空气质量、水位、人体存在、距离和风扇状态。",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                (void)properties;
                char buf[512];
                snprintf(buf, sizeof(buf),
                         "温度：%d℃；湿度：%d%%；烟雾：%d；火焰：%s；空气质量：%s（指数%d）；"
                         "水位：%d%%；人体存在：%s；距离：%dcm；风扇：%s。",
                         dht_temp_, dht_hum_, smoke_level_,
                         flame_detected_ ? "检测到火焰" : "正常",
                         air_bad_ ? "超标" : "正常", air_level_,
                         water_level_, radar_present_ ? "有人" : "无人",
                         radar_distance_cm_, fan_on_ ? "打开" : "关闭");
                return std::string(buf);
            });

        mcp.AddTool(
            "self.sensor.flame",
            "查询火焰传感器状态。当用户说“有没有火 / 查一下火焰传感器 / 着火了没”时调用。",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                (void)properties;
                return std::string(flame_detected_ ? "检测到火焰！" : "当前没有检测到火焰。");
            });

        mcp.AddTool(
            "self.sensor.air",
            "查询空气质量传感器状态。当用户说“空气怎么样 / 空气质量好不好 / 有没有异味”时调用。",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                (void)properties;
                return std::string(air_bad_ ? "空气质量超标！" : "当前空气质量正常。");
            });

        mcp.AddTool(
            "self.sensor.rain",
            "查询雨滴传感器状态。当用户说“下雨了吗 / 有没有雨水 / 查一下雨滴传感器”时调用。",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                (void)properties;
                return std::string(rain_detected_ ? "检测到雨水。" : "当前没有雨水。");
            });

        mcp.AddTool(
            "self.sensor.alarm",
            "打开或关闭声光报警模块。当用户说“打开声光报警 / 让它响 / 关掉报警”时调用。"
            "on = true 打开，false 关闭。",
            PropertyList({
                Property("on", kPropertyTypeBoolean, false),
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                const bool on = properties["on"].value<bool>();
                if (on) {
                    TriggerAlarm("manual", 60000);
                } else {
                    SetAlarm(false);
                }
                return std::string(on ? "声光报警已打开。" : "声光报警已关闭。");
            });
    }

    void InitializeButtons() {
        /* 白色按钮 = BOOT(GPIO0)：
         *   单击   = 真正静音 / 恢复（断开麦克风 + 功放，并拦下云端 TTS；有语音提示）
         *   双击   = 重置配网（清空 WiFi 并重新进入配网模式）
         *   长按   = 不绑定功能（避免误触关机导致断网）
         * 开机时按住仍然是进入配网模式，保留官方行为便于救砖。 */
        boot_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                /* 开机阶段忽略单击：否则一按就进配网模式，看起来像“重新初始化”。
                 * 需要配网时用双击（ResetWifiAndReconfigure）。 */
                return;
            }
            if (powered_off_) {
                TogglePower();
                return;
            }

            /* 已暂停时，单击直接恢复，避免“怎么按都叫不醒” */
            if (muted_) {
                ESP_LOGI(TAG, "BOOT：当前暂停，单击恢复");
                StartBootToggle(false);
                return;
            }

            /* 单击 = 激活聆听；正在说话时也走 StartListening（会先打断） */
            auto state = app.GetDeviceState();
            if (state == kDeviceStateIdle || state == kDeviceStateSpeaking) {
                app.StartListening();
                ESP_LOGI(TAG, "BOOT：激活聆听");
                app.PlaySound(Lang::Sounds::OGG_POPUP);
            }
        });
        /* 双击不再配网，避免误触导致断网/重新配网；改成三击配网。 */
        boot_button_.OnDoubleClick([this]() {
            ESP_LOGW(TAG, "BOOT：双击（无功能，配网请三击）");
        });
        boot_button_.OnMultipleClick([this]() {
            ESP_LOGW(TAG, "BOOT：三击，重新配网");
            ResetWifiAndReconfigure();
        }, 3);
        /* 长按 = LoRa 发送测试（给第二块板/传感器节点发一条文本）。
         * 不绑关机，避免按住 BOOT 稍久就断网。 */
        boot_button_.OnLongPress([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                return;
            }
            std::string err;
            if (lora_bridge_.SendTextDirect("AI->B", &err)) {
                ESP_LOGI(TAG, "LoRa 测试：已发送 AI->B");
                app.PlaySound(Lang::Sounds::OGG_POPUP);
            } else {
                ESP_LOGW(TAG, "LoRa 测试发送失败：%s", err.c_str());
            }
        });

        /* 注意：板上的黑色按钮是 RESET（直接接芯片 EN 脚），程序读不到它。 */

        /* 外接绿色按键：聆听（单击） */
        listen_button_.OnClick([this]() {
            ESP_LOGI(TAG, "外部按键：绿色 聆听");
            Application::GetInstance().Schedule([]() {
                auto& app = Application::GetInstance();
                const auto st = app.GetDeviceState();
                if (st == kDeviceStateIdle || st == kDeviceStateSpeaking) {
                    app.PlaySound(Lang::Sounds::OGG_RESUME);
                    app.StartListening();
                }
            });
        });

        /* 外接红色按键：停止（打断说话/退出聆听，回 idle） */
        stop_button_.OnClick([this]() {
            ESP_LOGI(TAG, "外部按键：红色 停止");
            Application::GetInstance().Schedule([]() {
                auto& app = Application::GetInstance();
                const auto st = app.GetDeviceState();
                if (st == kDeviceStateSpeaking) {
                    app.AbortSpeaking(kAbortReasonNone);
                }
                app.PlaySound(Lang::Sounds::OGG_PAUSE);
                if (st == kDeviceStateSpeaking || st == kDeviceStateListening) {
                    app.SetDeviceState(kDeviceStateIdle);
                }
            });
        });

        /* 追问窗口：回答完继续 listen 15 秒；超时自动 idle，避免一直听远处的人说话 */
        xTaskCreate([](void*) {
            int64_t listen_since = 0;
            while (true) {
                auto& app = Application::GetInstance();
                if (app.GetDeviceState() == kDeviceStateListening) {
                    if (listen_since == 0) {
                        listen_since = esp_timer_get_time();
                    } else if (esp_timer_get_time() - listen_since >
                               (int64_t)LISTENING_FOLLOWUP_MS * 1000) {
                        ESP_LOGI(TAG, "追问窗口超时，回到待机");
                        app.SetDeviceState(kDeviceStateIdle);
                        listen_since = 0;
                    }
                } else {
                    listen_since = 0;
                }
                vTaskDelay(pdMS_TO_TICKS(500));
            }
        }, "followup", 4096, nullptr, 2, nullptr);

        InitializeSensors();
    }

public:
    /*
     * 网络事件回调：WifiBoard 只留了一个回调槽，而 Application 也会在启动时注册它
     * 自己的回调（用于界面提示 + 置位"网络已连接"事件位）。谁后注册谁生效 ——
     * 如果我们在构造函数里直接注册，会被应用**覆盖掉**，播报永远不触发。
     *
     * 所以这里改成"链式接管"：应用注册的回调先存下来，用我们的包装器接管唯一的
     * 槽位 —— 事件到来时先做播报，再原样转发给应用，两边行为都不变。
     */
    void SetNetworkEventCallback(NetworkEventCallback callback) override {
        app_network_callback_ = std::move(callback);
        InstallNetworkAnnouncementWrapper();
    }

    /* 这块板 Wi-Fi 省电会导致掉线/重连，强制用性能模式。 */
    void SetPowerSaveLevel(PowerSaveLevel level) override {
        (void)level;
        WifiBoard::SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);
    }

    atk_dnesp32s3m_wifi() : boot_button_(BOOT_BUTTON_GPIO),
                            listen_button_(LISTEN_BUTTON_GPIO), stop_button_(STOP_BUTTON_GPIO) {
        /* 上电先静音：声光模块是低电平触发（GPIO38），芯片复位后引脚是高阻，
           模块会一直响到 InitializeSensors() 把它拉高为止 —— 而构造函数前面还有
           7~10 秒的 I2C 探测（视觉模块 / OLED 超时），现象就是"通电一直响，
           直到联网前后才停"。这里第一件事就把声光拉成不响，顺便把风扇也拉成关。 */
        gpio_config_t early_out = {};
        early_out.pin_bit_mask = (1ULL << SENSOR_SOUND_GPIO) | (1ULL << FAN_GPIO);
        early_out.mode = GPIO_MODE_OUTPUT;
        early_out.pull_up_en = GPIO_PULLUP_ENABLE;
        early_out.pull_down_en = GPIO_PULLDOWN_DISABLE;
        early_out.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&early_out);
        gpio_set_level(SENSOR_SOUND_GPIO, SOUND_ACTIVE_HIGH ? 0 : 1); /* 静音 */
        gpio_set_level(FAN_GPIO, FAN_ACTIVE_LOW ? 1 : 0);             /* 风扇关 */

        InitializeSh1106Display();

        esp_timer_create_args_t timer_args = {};
        timer_args.callback = &PowerOffTimerCallback;
        timer_args.arg = this;
        timer_args.dispatch_method = ESP_TIMER_TASK;
        timer_args.name = "pwr_off";
        if (esp_timer_create(&timer_args, &power_off_timer_) != ESP_OK) {
            ESP_LOGW(TAG, "创建关机定时器失败，关机将立即生效");
            power_off_timer_ = nullptr;
        }

        InitializeAmpPower();   // 必须在任何放音之前：先把功放置为断电
#if VISION_ENABLE
        InitializeVision();        // 必须在 InitializeSh1106Display() 之后（复用它的 I2C 总线）
        RegisterVisionCheckTool();
#endif
#if RELAY_BRIDGE_ENABLE
        InitializeRelayBridge();   // 4 路语音继电器模块：串口抓包 + 试发 + 控制
        RegisterRelayTools();
#endif
        InitializeLoraBridge();    // 正点原子 LoRa（透传模式）：发消息 / 查接收
        /* LoRa 收到的可打印文本同步显示到 OLED（放到主任务，避免在 RxTask 里碰 I2C） */
        lora_bridge_.SetRawHandler([this](const uint8_t* data, int len) {
            if (len <= 0 || len > 128) {
                return;
            }
            std::string text;
            for (int i = 0; i < len; ++i) {
                const uint8_t c = data[i];
                if (c == '\r' || c == '\n' || (c >= 0x20 && c < 0x7F)) {
                    text.push_back(static_cast<char>(c));
                } else {
                    return; /* 二进制/噪声不显示 */
                }
            }
            if (text.empty()) {
                return;
            }

            /* 1.3 寸 128x64 屏宽约 21 个 ASCII 字符，太长的整条数据会一直跑马灯。
             * 传感器节点格式 MG1,T=26,H=41,DHT=1,LIGHT=53,... 只取关键三项。 */
            std::string shown = text;
            if (text.rfind("MG1,", 0) == 0) {
                auto field = [&text](const char* key) -> std::string {
                    const std::string k(key);
                    const size_t p = text.find(k);
                    if (p == std::string::npos) {
                        return "";
                    }
                    const size_t begin = p + k.size();
                    const size_t end = text.find(',', begin);
                    return text.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
                };
                const std::string t = field("T=");
                const std::string h = field("H=");
                const std::string l = field("LIGHT=");
                if (!t.empty() || !h.empty() || !l.empty()) {
                    shown = "T" + t + " H" + h + " L" + l;
                }
            }
            if (shown.size() > 20) {
                shown.resize(20);
            }

            Application::GetInstance().Schedule([this, shown]() {
                if (display_ != nullptr) {
                    display_->SetChatMessage("lora", shown.c_str());
                }
            });
        });
        RegisterLoraTools();
        RegisterSensorTools();  // 火焰传感器 + 声光报警
        InitializeFan();
        RegisterFanTools();
        RegisterNetworkAnnouncement();  // 联网成功后播报一句提示
        InitializeButtons();
        /* 这条放在构造函数末尾，只为串口可验证（真正的静音在构造函数第一行就做了） */
        ESP_LOGI(TAG, "上电静音已生效：声光 GPIO%d=%d（低电平响），风扇 GPIO%d 已空闲",
                 SENSOR_SOUND_GPIO, SOUND_ACTIVE_HIGH ? 0 : 1, FAN_GPIO);
    }

    virtual Led* GetLed() override {
        static SingleLed led(BUILTIN_LED_GPIO);
        return &led;
    }

    virtual AudioCodec* GetAudioCodec() override {
        // INMP441(麦克风) + MAX98357A(功放) 直连 I2S，无编解码器芯片
        static AmpGatedCodec audio_codec(
            AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_SPK_GPIO_BCLK, AUDIO_I2S_SPK_GPIO_LRCK, AUDIO_I2S_SPK_GPIO_DOUT,
            AUDIO_I2S_MIC_GPIO_SCK, AUDIO_I2S_MIC_GPIO_WS, AUDIO_I2S_MIC_GPIO_DIN
        );
        // 功放跟着放音自动通断（软关机后保持断电，开机/放音时自动上电）
        static bool amp_gate_installed = [this]() {
            audio_codec.SetAmpGate([this](bool on) {
                if (on) {
                    AmpPowerOn();
                } else if (!powered_off_) {
                    /* 软关机流程里自己会断电，这里的掉电只针对"放音结束" */
                    AmpPowerOff();
                }
            });
            return true;
        }();
        (void)amp_gate_installed;
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        /* 屏幕裁掉时返回 NoDisplay（框架在启动时会直接调 GetDisplay()->SetupUI()，
           不能返回 nullptr，否则一上电就崩） */
        if (display_ == nullptr) {
            static NoDisplay no_display;
            return &no_display;
        }
        return display_;
    }

    virtual Backlight* GetBacklight() override {
        // SH1106 OLED 没有背光；板载 LCD 已弃用
        return nullptr;
    }
};

DECLARE_BOARD(atk_dnesp32s3m_wifi);
