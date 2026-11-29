#pragma once

#include "config.h"
#include "lora_protocol.h"

#include <driver/uart.h>

#include <esp_log.h>
#include <esp_timer.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

/**
 * 正点原子 ATK-LORA-01（SX1278，433MHz）串口桥 —— **透传模式**。
 *
 * 透传模式下模块不需要任何 AT 指令：往串口写什么字节，对面 LoRa 就收到什么字节。
 * 所以驱动就是一个 UART + 收发缓冲 + 两个 MCP 工具：
 *   self.lora.send   —— 把一句话/一串十六进制发到空中
 *   self.lora.status —— 看最近收到了什么（调试用）
 *
 * 接线（按正点原子 ATK-LORA-01 官方资料核对）：
 *   模块 TXD → ESP32 GPIO11 (RX)
 *   模块 RXD → ESP32 GPIO12 (TX)
 *   模块 MD0 → **3.3V**（= 无线收发/透传模式）；接 GND 则进入 AT/配置模式（波特率 115200）
 *   模块 AUX → 可以不接（空闲时输出低）
 *   模块 VCC → 5V，GND ↔ GND（共地）⚠️ 发射瞬间电流大，别用电脑 USB 口供电
 *   天线必须先装好再上电
 *
 * 一次性配置（PC 上用正点原子配置软件 + USB-TTL，只需做一次）：
 *   出厂默认：**9600 8N1**、信道 23（433MHz）、地址 0、空中速率 19.2Kbps、20dBm、透明传输。
 *   ⚠️ 两块 LoRa 的信道/地址/空中速率必须完全一致才能互通。
 *   AT 指令全大写，末尾必须跟 **\r\n**（0x0D 0x0A）；AT 模式串口固定 115200 8N1。
 *
 * 单模块自测（只有一块也能验证）：
 *   把 **MD0 接 GND**（进入 AT 模式，串口改 115200）→ 用 self.lora.send 发
 *   hex "41 54 0D 0A"（就是 "AT\r\n"）→ 应收到 "OK"。
 */
class LoraBridge {
public:
    LoraBridge() = default;

    ~LoraBridge() {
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

    void Init() {
#if !LORA_UART_ENABLE
        ESP_LOGW(kTag, "LoRa 未启用（config.h 里 LORA_UART_ENABLE=0）——接好线再改成 1");
#else
        mutex_ = xSemaphoreCreateMutex();
        if (mutex_ == nullptr) {
            ESP_LOGE(kTag, "创建互斥锁失败");
            return;
        }
        port_ = (uart_port_t)LORA_UART_PORT;
        baud_rate_ = LORA_UART_BAUD;

        /* 在 UART 接管引脚前，先读两根信号线的空闲电平：
         * LoRa 模块 TXD 空闲为高；任意一根为高就说明模块带电且接好。
         * 透传模式下 AT 不会应答，靠这个也能在 OLED 上显示 LoRa OK。 */
        gpio_config_t line_cfg = {};
        line_cfg.pin_bit_mask = (1ULL << LORA_UART_TX_PIN) | (1ULL << LORA_UART_RX_PIN);
        line_cfg.mode = GPIO_MODE_INPUT;
        line_cfg.pull_up_en = GPIO_PULLUP_DISABLE;
        line_cfg.pull_down_en = GPIO_PULLDOWN_ENABLE;
        line_cfg.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&line_cfg);
        vTaskDelay(pdMS_TO_TICKS(30));
        line_tx_level_ = gpio_get_level((gpio_num_t)LORA_UART_TX_PIN);
        line_rx_level_ = gpio_get_level((gpio_num_t)LORA_UART_RX_PIN);
        line_present_ = (line_tx_level_ != 0) || (line_rx_level_ != 0);
        ESP_LOGI(kTag, "LoRa 空闲电平: GPIO%d=%d GPIO%d=%d -> %s", (int)LORA_UART_TX_PIN,
                 line_tx_level_, (int)LORA_UART_RX_PIN, line_rx_level_,
                 line_present_ ? "模块在线" : "未检测到模块");

        uart_config_t cfg = {};
        cfg.baud_rate = baud_rate_;
        cfg.data_bits = UART_DATA_8_BITS;
        cfg.parity = UART_PARITY_DISABLE;
        cfg.stop_bits = UART_STOP_BITS_1;
        cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        cfg.source_clk = UART_SCLK_DEFAULT;

        esp_err_t err = uart_driver_install(port_, 2048, 1024, 0, nullptr, 0);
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
        err = uart_set_pin(port_, (int)LORA_UART_TX_PIN, (int)LORA_UART_RX_PIN, UART_PIN_NO_CHANGE,
                           UART_PIN_NO_CHANGE);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "uart_set_pin 失败: %s", esp_err_to_name(err));
            uart_driver_delete(port_);
            return;
        }
        uart_flush_input(port_);

#if LORA_MD0_GPIO >= 0
        /* MD0 接 GPIO 时，由固件切换：低=AT 配置模式，高=透传模式 */
        gpio_config_t md0 = {};
        md0.pin_bit_mask = 1ULL << LORA_MD0_GPIO;
        md0.mode = GPIO_MODE_OUTPUT;
        md0.pull_up_en = GPIO_PULLUP_DISABLE;
        md0.pull_down_en = GPIO_PULLDOWN_DISABLE;
        md0.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&md0);
        gpio_set_level((gpio_num_t)LORA_MD0_GPIO, 1); /* 默认透传 */
#endif

        enabled_ = true;
        xTaskCreate(RxTask, "lora_uart", 4096, this, 4, &task_);
        ESP_LOGI(kTag, "LoRa 串口桥已就绪：UART%d TX=GPIO%d RX=GPIO%d %d 8N1（透传模式）",
                 (int)port_, (int)LORA_UART_TX_PIN, (int)LORA_UART_RX_PIN, baud_rate_);
#endif
    }

    bool enabled() const { return enabled_; }
    bool line_present() const { return line_present_; }
    int baud_rate() const { return baud_rate_; }
    uint32_t rx_total() const { return rx_total_; }

    /**
     * 检测 LoRa 模块是否在线：分别用 115200 / 9600 发 "AT\r\n"，
     * 看是否收到 "OK" 或 "+MODEL" 应答。
     *
     * - MD0 接 GND（AT 模式，115200）→ 会应答，返回 true
     * - MD0 接 3.3V（透传，9600）→ 单模块不会应答，返回 false
     *   （想单模块自检，把 MD0 临时接 GND，或给 MD0 接 GPIO 并设置 LORA_MD0_GPIO）
     *
     * 检测期间暂停接收任务，结束后恢复原来的透传波特率。
     */
    bool Probe(std::string* detail) {
#if !LORA_UART_ENABLE
        if (detail != nullptr) {
            *detail = "LoRa 未启用（config.h: LORA_UART_ENABLE=0）";
        }
        return false;
#else
        if (!enabled_) {
            if (detail != nullptr) {
                *detail = "LoRa 串口未初始化";
            }
            return false;
        }
        /* 探测会改波特率并直接读串口，和发送互斥 */
        if (mutex_ == nullptr || xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) != pdTRUE) {
            if (detail != nullptr) {
                *detail = "LoRa 串口忙，稍后再试";
            }
            return false;
        }
        if (task_ != nullptr) {
            vTaskSuspend(task_);
        }

#if LORA_MD0_GPIO >= 0
        /* 拉低 MD0 → AT/配置模式 */
        gpio_set_level((gpio_num_t)LORA_MD0_GPIO, 0);
        vTaskDelay(pdMS_TO_TICKS(50));
#endif

        bool ok = false;
        std::string all;
        const int bauds[] = {115200, 9600};
        for (int baud : bauds) {
            uart_set_baudrate(port_, baud);
            uart_flush_input(port_);
            const char at[] = "AT\r\n";
            uart_write_bytes(port_, at, sizeof(at) - 1);

            std::string rx;
            const int64_t start = esp_timer_get_time();
            while (esp_timer_get_time() - start < 800000) { /* 最多等 800ms */
                uint8_t buf[64];
                const int n = uart_read_bytes(port_, buf, sizeof(buf), pdMS_TO_TICKS(100));
                if (n > 0) {
                    rx.append(reinterpret_cast<const char*>(buf), n);
                    if (rx.find("OK") != std::string::npos ||
                        rx.find("+MODEL") != std::string::npos) {
                        ok = true;
                        break;
                    }
                }
            }
            all += "[" + std::to_string(baud) + "] " + rx + " ";
            if (ok) {
                break;
            }
        }

        const bool at_ok = ok;
        /* 透传模式下 AT 不会应答；此时用启动时读到的 TXD 空闲高电平判断模块在线 */
        if (!ok && line_present_) {
            ok = true;
            all += "；TXD 空闲高电平（透传模式，模块在线）";
        }

#if LORA_MD0_GPIO >= 0
        /* 恢复高电平 → 透传模式 */
        gpio_set_level((gpio_num_t)LORA_MD0_GPIO, 1);
#endif
        uart_set_baudrate(port_, LORA_UART_BAUD);
        uart_flush_input(port_);
        if (task_ != nullptr) {
            vTaskResume(task_);
        }
        xSemaphoreGive(mutex_);

        if (detail != nullptr) {
            if (ok) {
                *detail = at_ok ? ("AT 应答：" + all) : ("模块在线：" + all);
            } else {
                *detail = "AT 无应答且未检测到空闲高电平（" + all + "）";
            }
        }
        return ok;
#endif
    }

    /** 收到**合法帧**时回调（已校验 CRC）；用于上层做业务处理 */
    void SetFrameHandler(LoraFrameHandler handler) { parser_.SetHandler(std::move(handler)); }

    /** 收到任意原始字节时回调（用于 OLED 显示等）；在 LoRa RxTask 里调用，回调里别阻塞 */
    using LoraRawHandler = std::function<void(const uint8_t*, int)>;
    void SetRawHandler(LoraRawHandler handler) { raw_handler_ = std::move(handler); }

    uint32_t good_frames() const { return parser_.good_frames(); }
    uint32_t bad_frames() const { return parser_.bad_frames(); }

    /**
     * 按帧协议发一条消息。
     * @param dst     目标节点 ID（LORA_BROADCAST = 广播）
     * @param type    LoraMsgType
     * @param payload 负载（一般是 UTF-8 文本）
     */
    bool SendFrame(uint8_t dst, uint8_t type, const std::string& payload, std::string* error) {
        if (!enabled_) {
            if (error != nullptr) {
                *error = "LoRa 未启用（config.h: LORA_UART_ENABLE=0）";
            }
            return false;
        }
        if (payload.size() > LORA_MAX_PAYLOAD) {
            if (error != nullptr) {
                *error = "负载太长（最多 200 字节）";
            }
            return false;
        }
        uint8_t frame[8 + LORA_MAX_PAYLOAD + 2];
        const size_t len = LoraBuildFrame(dst, (uint8_t)LORA_NODE_ID, type, next_seq_++, payload,
                                          frame, sizeof(frame));
        if (len == 0) {
            if (error != nullptr) {
                *error = "组帧失败";
            }
            return false;
        }
        next_seq_ = (uint8_t)(next_seq_ == 0 ? 1 : next_seq_);
        ESP_LOGI(kTag, "TX 帧 type=0x%02X dst=%u len=%u 负载=%s", (unsigned)type, (unsigned)dst,
                 (unsigned)payload.size(), payload.c_str());
        return SendBytes(frame, len, error);
    }

    /** 发原始字节 */
    bool SendBytes(const uint8_t* data, size_t len, std::string* error) {
        if (!enabled_) {
            if (error != nullptr) {
                *error = "LoRa 未启用（config.h: LORA_UART_ENABLE=0）";
            }
            return false;
        }
        if (len == 0 || len > 256) {
            if (error != nullptr) {
                *error = "长度不合法（1~256 字节）";
            }
            return false;
        }
        /* 多个任务（心跳 Pong / MCP 工具）可能同时发，必须串行化，避免帧交错。
         * 接收任务/传感器流可能短暂占锁，等待 1 秒再放弃。 */
        if (mutex_ == nullptr || xSemaphoreTake(mutex_, pdMS_TO_TICKS(1000)) != pdTRUE) {
            /* 诊断锁被谁占着，并降级为直写，避免用户语音发送永远失败 */
            TaskHandle_t holder = (mutex_ != nullptr) ? xSemaphoreGetMutexHolder(mutex_) : nullptr;
            ESP_LOGW(kTag, "LoRa 忙：holder=%s，降级直写",
                     holder != nullptr ? pcTaskGetName(holder) : "null");
            const int written = uart_write_bytes(port_, data, len);
            return written == (int)len;
        }
        const int written = uart_write_bytes(port_, data, len);
        xSemaphoreGive(mutex_);
        return written == (int)len;
    }

    /** 发文本（自动补 CRLF —— 正点原子的 AT 指令要求以 \r\n 结尾） */
    bool SendText(const std::string& text, std::string* error) {
        std::string payload = text;
        if (payload.size() < 2 || payload.compare(payload.size() - 2, 2, "\r\n") != 0) {
            payload += "\r\n";
        }
        ESP_LOGI(kTag, "TX 文本(%u 字节): %s", (unsigned)payload.size(), text.c_str());
        return SendBytes(reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), error);
    }

    /** 测试用：绕过互斥锁直接写串口（只用于 BOOT 长按测试） */
    bool SendTextDirect(const std::string& text, std::string* error) {
        if (!enabled_) {
            if (error != nullptr) {
                *error = "LoRa 未启用";
            }
            return false;
        }
        std::string payload = text;
        if (payload.size() < 2 || payload.compare(payload.size() - 2, 2, "\r\n") != 0) {
            payload += "\r\n";
        }
        const int written = uart_write_bytes(port_, payload.data(), payload.size());
        if (written != (int)payload.size()) {
            if (error != nullptr) {
                *error = "写入串口失败";
            }
            return false;
        }
        ESP_LOGI(kTag, "TX 文本(直写 %u 字节): %s", (unsigned)payload.size(), text.c_str());
        return true;
    }

    /** 发十六进制（AT 指令自测用，例如 "AT" → 41 54，或直接写 "41 54"） */
    bool SendHex(const std::string& hex, std::string* error) {
        uint8_t bytes[256];
        int len = 0;
        int hi = -1;
        for (char c : hex) {
            if (c == ' ' || c == ',' || c == '-') {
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
                    *error = std::string("非法十六进制字符: ") + c;
                }
                return false;
            }
            if (hi < 0) {
                hi = v;
            } else {
                if (len >= (int)sizeof(bytes)) {
                    if (error != nullptr) {
                        *error = "太长";
                    }
                    return false;
                }
                bytes[len++] = (uint8_t)((hi << 4) | v);
                hi = -1;
            }
        }
        if (len == 0 || hi >= 0) {
            if (error != nullptr) {
                *error = "十六进制串不合法（要成对）";
            }
            return false;
        }
        ESP_LOGI(kTag, "TX 十六进制 %d 字节", len);
        return SendBytes(bytes, len, error);
    }

    /** 最近收到的数据：hex=true 返回十六进制，false 返回可打印文本 */
    std::string DumpRecent(int max_bytes, bool as_hex) const {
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
            const uint8_t c = recent_[idx];
            if (as_hex) {
                snprintf(b, sizeof(b), "%02X ", c);
                out += b;
            } else {
                out += (c >= 0x20 && c < 0x7F) ? (char)c : '.';
            }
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

private:
    static constexpr const char* kTag = "lora_bridge";
    static constexpr int kRecentCap = 1024;

    static void RxTask(void* arg) {
        auto* self = static_cast<LoraBridge*>(arg);
        uint8_t buf[256];
        for (;;) {
            const int n = uart_read_bytes(self->port_, buf, sizeof(buf), pdMS_TO_TICKS(50));
            if (n > 0) {
                self->HandleRx(buf, n);
            }
        }
    }

    void HandleRx(const uint8_t* data, int len) {
        /* 原始字节进缓冲区（调试用），同时喂给帧解析器 */
        if (mutex_ != nullptr && xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) == pdTRUE) {
            for (int i = 0; i < len; ++i) {
                recent_[recent_head_] = data[i];
                recent_head_ = (recent_head_ + 1) % kRecentCap;
                if (recent_len_ < kRecentCap) {
                    ++recent_len_;
                }
            }
            xSemaphoreGive(mutex_);
        }
        rx_total_ += len;
        /* 先记住"已经被正确解析的帧数"，喂完之后没变，说明这段字节不是完整帧（多半是噪声） */
        const uint32_t before = parser_.good_frames();
        parser_.Feed(data, (size_t)len);

        /* 只在"没有解析出合法帧"时打原始字节，避免正常通信时刷屏 */
        if (parser_.good_frames() == before) {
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
            ESP_LOGI(kTag, "RX 原始 %d 字节: %s | %s", len, hex, ascii);
        }

        if (raw_handler_ != nullptr) {
            raw_handler_(data, len);
        }
    }

    bool enabled_ = false;
    bool line_present_ = false;
    int line_tx_level_ = 0;
    int line_rx_level_ = 0;
    uart_port_t port_ = UART_NUM_2;
    int baud_rate_ = 115200;
    TaskHandle_t task_ = nullptr;
    mutable SemaphoreHandle_t mutex_ = nullptr;

    uint8_t recent_[kRecentCap] = {};
    int recent_len_ = 0;
    int recent_head_ = 0;
    uint32_t rx_total_ = 0;
    LoraFrameParser parser_;
    uint8_t next_seq_ = 1;
    LoraRawHandler raw_handler_;
};
