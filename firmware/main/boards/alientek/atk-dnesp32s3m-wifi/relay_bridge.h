#pragma once

#include "config.h"

#include <driver/uart.h>
#include <driver/gpio.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <esp_log.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

/**
 * 4 路语音继电器模块的串口桥。
 *
 * 为什么需要它：这类模块的串口协议各家都不一样（有的像 AT 指令，有的是
 * "A0 通道 动作 校验" 这类十六进制帧），卖家资料经常不给。所以这个类做三件事：
 *
 *   1) **抓包**：把模块发出来的每个字节按十六进制打进串口日志
 *      —— 你对着模块说它的命令词 / 按它的按键，我们就能看到协议长什么样
 *   2) **扫波特率**：9600/19200/38400/57600/115200 轮流试，哪个波特率下收到的
 *      字节是整齐的帧，哪个就是对的（乱码说明波特率不对）
 *   3) **试发**：按 channel/action 查 config.h 里配置好的帧发出去；帧还没标定时
 *      也可以直接发任意十六进制串（试哪路继电器会"咔"一声）
 *
 * ⚠️ 接线：
 *   模块 TX ──[10kΩ 串]──┬──→ ESP32 RX (GPIO13)   ← 模块 TX 多半是 5V，必须分压
 *                       └──[20kΩ]── GND
 *   ESP32 TX (GPIO14) ────────→ 模块 RX           ← 3.3V 直连即可
 *   模块 GND ──────────────── ESP32 GND           ← 必须共地
 *   模块电源用它自己的 5~24V/>1A，不要从模块取电给主板
 *
 * 实现放在头文件里（inline）：这样不必往板级目录新增 .cc 文件。
 * 原因见 main/CMakeLists.txt 里 file(GLOB BOARD_SOURCES) 上面的注释 ——
 * 新增源文件需要重新跑 CMake 配置，而这套工程的重配置目前有别的坑。
 */
class RelayBridge {
public:
    RelayBridge() = default;

    ~RelayBridge() {
        if (task_ != nullptr) {
            vTaskDelete(task_);
            task_ = nullptr;
        }
        if (enabled_) {
            uart_driver_delete(port_);
            enabled_ = false;
        }
        if (mutex_ != nullptr) {
            vSemaphoreDelete(mutex_);
            mutex_ = nullptr;
        }
    }

    /** 按 config.h 打开串口并启动接收任务；未启用时直接返回。 */
    void Init() {
#if !RELAY_UART_ENABLE
        ESP_LOGI(kTag, "继电器串口桥未启用（config.h 里 RELAY_UART_ENABLE=0）");
#else
        mutex_ = xSemaphoreCreateMutex();
        if (mutex_ == nullptr) {
            ESP_LOGE(kTag, "创建互斥锁失败");
            return;
        }

        port_ = (uart_port_t)RELAY_UART_PORT;
        baud_rate_ = RELAY_UART_BAUD;

        uart_config_t cfg = {};
        cfg.baud_rate = baud_rate_;
        cfg.data_bits = UART_DATA_8_BITS;
        cfg.parity = UART_PARITY_DISABLE;
        cfg.stop_bits = UART_STOP_BITS_1;
        cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        cfg.source_clk = UART_SCLK_DEFAULT;

        esp_err_t err = uart_driver_install(port_, 1024, 1024, 0, nullptr, 0);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "uart_driver_install 失败: %s", esp_err_to_name(err));
            return;
        }
        err = uart_param_config(port_, &cfg);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "uart_param_config 失败: %s", esp_err_to_name(err));
            uart_driver_delete(port_);
            return;
        }
        const int relay_rx = (int)RELAY_UART_RX_PIN;
        err = uart_set_pin(port_, (int)RELAY_UART_TX_PIN,
                           relay_rx < 0 ? UART_PIN_NO_CHANGE : relay_rx,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "uart_set_pin 失败: %s", esp_err_to_name(err));
            uart_driver_delete(port_);
            return;
        }
        uart_flush_input(port_);

        enabled_ = true;
        xTaskCreate(RxTask, "relay_uart", 4096, this, 4, &task_);

#if RELAY_UART_LOOPBACK_TEST
        /* 自环测试：发一帧看能不能收到自己（需要把 GPIO13/GPIO14 用杜邦线短接） */
        RunLoopbackTest();
#endif

        ESP_LOGI(kTag,
                 "继电器串口桥已就绪：UART%d TX=GPIO%d RX=GPIO%d %d 8N1（CI-73T 协议 AA55|msgno|55AA）",
                 (int)port_, (int)RELAY_UART_TX_PIN, (int)RELAY_UART_RX_PIN, baud_rate_);

#if RELAY_PROBE_ON_BOOT
        /* 协议还没标定（config.h 里 8 个帧都是空的）→ 开机自动轮发候选帧。
         * 这样你只要"听继电器咔不咔"就能找到协议，不需要联网或大模型。 */
        probing_ = (strlen(RELAY_FRAME_CH1_ON) == 0);
        if (probing_) {
            ESP_LOGW(kTag, "协议未标定 → 每 2 秒发一个候选帧（AA 55 01..10 / FF），"
                           "注意听继电器：哪一帧让某一路「咔」一声，就把那一行日志发我");
        }
#endif
#endif
    }

    bool enabled() const { return enabled_; }
    int baud_rate() const { return baud_rate_; }
    bool baud_sweep() const { return baud_sweep_; }
    uint32_t rx_total() const { return rx_total_; }

    /** 发一帧十六进制数据（"A0 01 01 A2" 或 "A00101A2" 都行）。 */
    bool SendHex(const std::string& hex, std::string* error) {
        if (!enabled_) {
            if (error != nullptr) {
                *error = "继电器串口未启用（config.h: RELAY_UART_ENABLE=0）";
            }
            return false;
        }
        uint8_t bytes[64];
        int len = 0;
        int hi = -1;
        for (char c : hex) {
            if (c == ' ' || c == ',' || c == '-' || c == '\t') {
                continue;
            }
            int v;
            if (c >= '0' && c <= '9') {
                v = c - '0';
            } else if (c >= 'a' && c <= 'f') {
                v = c - 'a' + 10;
            } else if (c >= 'A' && c <= 'F') {
                v = c - 'A' + 10;
            } else {
                if (error != nullptr) {
                    *error = std::string("非法的十六进制字符: ") + c;
                }
                return false;
            }
            if (hi < 0) {
                hi = v;
            } else {
                if (len >= (int)sizeof(bytes)) {
                    if (error != nullptr) {
                        *error = "帧太长（最多 64 字节）";
                    }
                    return false;
                }
                bytes[len++] = (uint8_t)((hi << 4) | v);
                hi = -1;
            }
        }
        if (hi >= 0 || len == 0) {
            if (error != nullptr) {
                *error = "十六进制串位数不对（要成对）";
            }
            return false;
        }

        if (mutex_ == nullptr || xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) != pdTRUE) {
            if (error != nullptr) {
                *error = "继电器串口忙";
            }
            return false;
        }
        const int written = uart_write_bytes(port_, bytes, len);
        xSemaphoreGive(mutex_);
        char hexout[3 * 64 + 1];
        int pos = 0;
        for (int i = 0; i < len; ++i) {
            pos += snprintf(hexout + pos, sizeof(hexout) - pos, "%02X ", bytes[i]);
        }
        ESP_LOGI(kTag, "TX %d 字节: %s", len, hexout);
        return written == len;
    }

    /** 最近收到的数据（十六进制字符串，最旧→最新） */
    std::string DumpRecent(int max_bytes) const {
        std::string out;
        if (mutex_ == nullptr || xSemaphoreTake(mutex_, pdMS_TO_TICKS(500)) != pdTRUE) {
            return out;
        }
        int count = recent_len_;
        if (count > max_bytes) {
            count = max_bytes;
        }
        char b[8];
        for (int i = 0; i < count; ++i) {
            const int idx = (recent_head_ - count + i + kRecentCap * 2) % kRecentCap;
            snprintf(b, sizeof(b), "%02X ", recent_[idx]);
            out += b;
        }
        xSemaphoreGive(mutex_);
        return out;
    }

    void ClearRecent() {
        if (mutex_ == nullptr || xSemaphoreTake(mutex_, pdMS_TO_TICKS(500)) != pdTRUE) {
            return;
        }
        recent_len_ = 0;
        recent_head_ = 0;
        xSemaphoreGive(mutex_);
    }

    void SetBaudSweep(bool on) {
        if (!enabled_) {
            return;
        }
        baud_sweep_ = on;
        ESP_LOGW(kTag, "扫波特率模式: %s", on ? "开" : "关");
    }

private:
    static constexpr const char* kTag = "relay_bridge";
    static constexpr int kSweepDwellMs = 3000;
#if RELAY_PROBE_ON_BOOT
    static constexpr int kProbeDwellMs = RELAY_PROBE_DWELL_MS;
#endif
    static constexpr int kRecentCap = 1024;

    static void RxTask(void* arg) {
        auto* self = static_cast<RelayBridge*>(arg);
        uint8_t buf[256];
        int sweep_index = 0;
        TickType_t sweep_start = xTaskGetTickCount();
        static const int kSweepBaunds[] = {9600, 19200, 38400, 57600, 115200};

        for (;;) {
#if RELAY_PROBE_ON_BOOT
            /* 协议未标定：每 3 秒发一个候选帧，让你靠"听继电器"就能确定协议 */
            if (self->probing_) {
                if (xTaskGetTickCount() - self->probe_last_ > pdMS_TO_TICKS(self->probe_dwell_ms_)) {
                    self->probe_last_ = xTaskGetTickCount();
                    self->SendProbeFrame();
                }
            }
#endif
            /* 扫波特率：每 3 秒换一档，并把当前档位打出来，
             * 这样"哪个波特率下字节是整齐的帧"一目了然 */
            if (self->baud_sweep_) {
                if (xTaskGetTickCount() - sweep_start > pdMS_TO_TICKS(kSweepDwellMs)) {
                    sweep_index =
                        (sweep_index + 1) % (int)(sizeof(kSweepBaunds) / sizeof(kSweepBaunds[0]));
                    self->baud_rate_ = kSweepBaunds[sweep_index];
                    uart_set_baudrate(self->port_, self->baud_rate_);
                    uart_flush_input(self->port_);
                    sweep_start = xTaskGetTickCount();
                    ESP_LOGW(kTag, "== 波特率切到 %d（在这个档位下对模块说命令词/按按键）==",
                             self->baud_rate_);
                }
            }
            const int n = uart_read_bytes(self->port_, buf, sizeof(buf), pdMS_TO_TICKS(50));
            if (n > 0) {
                self->HandleRx(buf, n);
            }
        }
    }

#if RELAY_PROBE_ON_BOOT
#if RELAY_UART_LOOPBACK_TEST
    /*
     * 串口自环测试：发一帧、看能不能收到自己。
     * 目的是把"我们的问题"和"模块的问题"一刀切开：
     *   成功 → UART/引脚/代码都对，问题在模块侧（TX-RX 方向、接线、电平）
     *   失败 → 这两个脚被板载外设占了，或者线/焊点有问题
     */
    void RunLoopbackTest() {
        const char* frame = "AA 55 01 55 AA";
        ClearRecent();
        std::string err;
        SendHex(frame, &err);
        vTaskDelay(pdMS_TO_TICKS(400));
        const std::string got = DumpRecent(32);
        ESP_LOGW(kTag, "自环测试：TX=%s  期待收到自己的帧", frame);
        if (got.find("AA 55 01 55 AA") != std::string::npos) {
            ESP_LOGW(kTag, "★ 自环测试【成功】：收到 %s → 我们的 UART/引脚/代码全正常，"
                           "问题在模块那一侧（TX/RX 方向、接线或电平）",
                     got.c_str());
        } else {
            ESP_LOGE(kTag, "✗ 自环测试【失败】（收到：%s）→ 请把 GPIO%d 和 GPIO%d 用一根杜邦线"
                           "直接短接后重启；若已短接仍失败，说明这两个脚被板载外设占用或接触不良",
                     got.empty() ? "(空)" : got.c_str(), (int)RELAY_UART_TX_PIN,
                     (int)RELAY_UART_RX_PIN);
        }
    }
#endif

    /* CI-73T 模组的串口协议（来自厂商资料 readme.txt + jx_uart_send.c）：
     *
     *     帧格式：  AA 55 | msgno | [param1 ...] | 55 AA
     *              msgno 按"串口输入触发行为"的顺序编号，从 1 开始
     *              param：整数 4 字节 / 小数 8 字节 / 字符 1 字节，低位在前
     *     波特率：  9600 8N1（厂商 pin_config 里 UART1_RX/TX 都是 9600）
     *     已知行为（厂商默认固件）：1=Rset、2=Prohibition(禁止)、3=Start(启动)、255=F22
     *
     * 所以这里把 msgno 从 1 试到 16，再试 0xFF —— 每发一个就观察：
     *   · 哪一路继电器「咔」了一声      → msgno 对应的就是那一路的开/关
     *   · 模块是否不再响应「你好小宝」   → msgno 就是"禁止/启动"（我们要的闭嘴指令）
     */
    static constexpr int kProbeMsgNos[] = {1, 2,  3,  4,  5,  6,  7,  8,
                                           9, 10, 11, 12, 13, 14, 15, 16, 0xFF};

    void SendProbeFrame() {
        constexpr int n = (int)(sizeof(kProbeMsgNos) / sizeof(kProbeMsgNos[0]));
        if (probe_index_ >= n) {
            probing_ = false;
            return;
        }
        const int msgno = kProbeMsgNos[probe_index_];
        char frame[16];
        snprintf(frame, sizeof(frame), "AA 55 %02X 55 AA", msgno);

        /* 厂商默认固件里 2=Prohibition(禁止)、3=Start(启动) —— 这两个要留足时间让人
         * 去试它自己的语音（说「你好小宝」看它还理不理），所以停 20 秒；
         * 其余帧用 RELAY_PROBE_DWELL_MS（默认 5 秒），方便听清是哪一路。 */
        probe_dwell_ms_ = (msgno == 2 || msgno == 3) ? 20000 : RELAY_PROBE_DWELL_MS;
        if (msgno == 2) {
            ESP_LOGW(kTag, "== 试探 %d/%d：发帧 %s ==", probe_index_ + 1, n, frame);
            ESP_LOGW(kTag, "   ★ 现在开始 20 秒内对模块说「你好小宝」：如果它不理你了，"
                           "说明「禁止」指令生效 —— 这就是我们要的闭嘴指令！");
        } else if (msgno == 3) {
            ESP_LOGW(kTag, "== 试探 %d/%d：发帧 %s ==", probe_index_ + 1, n, frame);
            ESP_LOGW(kTag, "   ★ 再试一次「你好小宝」：如果它又理你了，说明「启动」指令也对了");
        } else {
            ESP_LOGW(kTag, "== 试探 %d/%d：发帧 %s  ← 看：哪路继电器「咔」了？==",
                     probe_index_ + 1, n, frame);
        }
        std::string err;
        SendHex(frame, &err);
        probe_index_++;
        if (probe_index_ >= n) {
            /* 只跑一轮，不再无限循环：否则接了负载会每 70 秒反复吸合。 */
            probing_ = false;
            ESP_LOGW(kTag, "试探结束：17 帧已发完。按 RST 可重跑；"
                           "标定完请把 RELAY_PROBE_ON_BOOT 改成 0");
        }
    }
#endif

    void HandleRx(const uint8_t* data, int len) {
        AppendRecent(data, len);
        rx_total_ += len;

        /* 十六进制 + 可打印字符：一眼看出是"整齐的帧"还是"波特率不对的乱码" */
        char hex[3 * 48 + 1];
        char ascii[49];
        int pos = 0;
        int apos = 0;
        const int show = len > 48 ? 48 : len;
        for (int i = 0; i < show; ++i) {
            pos += snprintf(hex + pos, sizeof(hex) - pos, "%02X ", data[i]);
            ascii[apos++] = (data[i] >= 0x20 && data[i] < 0x7F) ? (char)data[i] : '.';
        }
        hex[pos] = 0;
        ascii[apos] = 0;
        ESP_LOGI(kTag, "[%d baud] RX %d 字节: %s | %s", baud_rate_, len, hex, ascii);
    }

    void AppendRecent(const uint8_t* data, int len) {
        if (mutex_ == nullptr || xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) != pdTRUE) {
            return;
        }
        for (int i = 0; i < len; ++i) {
            recent_[recent_head_] = data[i];
            recent_head_ = (recent_head_ + 1) % kRecentCap;
            if (recent_len_ < kRecentCap) {
                ++recent_len_;
            }
        }
        xSemaphoreGive(mutex_);
    }

    bool enabled_ = false;
    uart_port_t port_ = UART_NUM_1;
    int baud_rate_ = 9600;
    TaskHandle_t task_ = nullptr;
    mutable SemaphoreHandle_t mutex_ = nullptr;

    uint8_t recent_[kRecentCap] = {};
    int recent_len_ = 0;
    int recent_head_ = 0;
    uint32_t rx_total_ = 0;
    volatile bool baud_sweep_ = false;
#if RELAY_PROBE_ON_BOOT
    bool probing_ = false;
    int probe_index_ = 0;
    TickType_t probe_last_ = 0;
    int probe_dwell_ms_ = 2000; /* 发 msgno=2/3 时会临时调大到 20 秒，留时间测语音 */
#endif
};
