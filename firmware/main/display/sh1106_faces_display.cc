#include "sh1106_faces_display.h"

#include "assets/lang_config.h"
#include "tiny_ascii_font.h"
#include "tiny_cjk_font.h"

#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>

#include <cstring>
#include <ctime>

#define TAG "Sh1106Faces"

/* 动画刷新周期：33ms => 约 30 帧/秒 (采用 esp32-sh1106 sketch 的帧率) */
#define ANIM_PERIOD_MS 33

/* ---------------- 版面 ---------------- */
/* 屏幕 128x64：上面放表情，下面留 18px 显示时间/字幕。
 * 表情原本是 128x64 画的，这里整体等比缩小到 44px 高（宽 88px，水平居中）；
 * 第 44 行留空、第 45 行画一条 1px 分隔线，让版面看起来更精致。 */
#define TEXT_STRIP_TOP 46
#define TEXT_BASELINE (TEXT_STRIP_TOP + 13) /* 16px 字体的基线 */
#define FACE_REGION_H 44
#define FACE_SCALE ((float)FACE_REGION_H / (float)FACE_HEIGHT)
#define FACE_OFF_X ((SH1106_WIDTH - (int)(SH1106_WIDTH * FACE_SCALE)) / 2)

/* 字幕跑马灯：先停一下，再每 N 帧移动 1 像素 */
#define SCROLL_HOLD_FRAMES 20
#define SCROLL_FRAMES_PER_PX 2
#define SCROLL_GAP_PX 14

/* 新消息显示后，即使没在说话也继续显示这么久（毫秒）——
 * 这样"网络已连接，请您吩咐"这类系统播报也能在 OLED 上看到，
 * 而不是一秒钟就被时钟顶掉。 */
#define SUBTITLE_LINGER_MS 6000

/* 字形缓存上限（一条消息最多 64 个，长期运行也就几百个） */
#define GLYPH_CACHE_MAX 1200

/* UTF-8 解码：返回消耗的字节数，失败返回 0 */
static int Utf8Decode(const char* s, uint32_t* cp) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(s);
    if (p[0] == 0) {
        return 0;
    }
    if (p[0] < 0x80) {
        *cp = p[0];
        return 1;
    }
    if ((p[0] & 0xE0) == 0xC0 && p[1] != 0) {
        *cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && p[1] != 0 && p[2] != 0) {
        *cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && p[1] != 0 && p[2] != 0 && p[3] != 0) {
        *cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
              ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return 4;
    }
    *cp = '?';
    return 1;
}

/* 字形位图放 PSRAM（没有 PSRAM 就退回内部 RAM） */
static uint8_t* GlyphAlloc(size_t bytes) {
    bool has_psram = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0;
    uint8_t* p = static_cast<uint8_t*>(heap_caps_malloc(
        bytes, (has_psram ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL) | MALLOC_CAP_8BIT));
    return p;
}

Sh1106FacesDisplay::Sh1106FacesDisplay(int sda_io, int scl_io, uint8_t addr, i2c_port_t port) {
    width_ = SH1106_WIDTH;
    height_ = SH1106_HEIGHT;

    mutex_ = xSemaphoreCreateMutex();
    if (mutex_ == nullptr) {
        ESP_LOGE(TAG, "创建互斥锁失败");
        return;
    }

    esp_err_t err = sh1106_init(&oled_, sda_io, scl_io, addr, port);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SH1106 初始化失败: %s", esp_err_to_name(err));
        return;
    }

    // 开机先画一个兴奋脸，确认屏幕点起来了
    face_draw(fb_, FACE_WAKE_EXCITED, 0);
    sh1106_update(&oled_, fb_);

    xTaskCreate(AnimTask, "sh1106_faces", 4096, this, 5, &task_);
    ESP_LOGI(TAG, "SH1106 表情屏已就绪 (SDA=%d SCL=%d I2C=%d) ANIM_PERIOD_MS=%d", sda_io, scl_io, (int)port, ANIM_PERIOD_MS);
}

Sh1106FacesDisplay::~Sh1106FacesDisplay() {
    if (task_ != nullptr) {
        vTaskDelete(task_);
        task_ = nullptr;
    }
    for (auto& g : glyphs_) {
        if (g.bitmap != nullptr) {
            heap_caps_free(g.bitmap);
            g.bitmap = nullptr;
        }
    }
    glyphs_.clear();
    if (mutex_ != nullptr) {
        vSemaphoreDelete(mutex_);
        mutex_ = nullptr;
    }
    if (oled_.dev != nullptr) {
        sh1106_set_display(&oled_, false);
    }
}

bool Sh1106FacesDisplay::Lock(int timeout_ms) {
    if (mutex_ == nullptr) {
        return false;
    }
    return xSemaphoreTake(mutex_, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void Sh1106FacesDisplay::Unlock() {
    if (mutex_ != nullptr) {
        xSemaphoreGive(mutex_);
    }
}

void Sh1106FacesDisplay::SetStatus(const char* status) {
    if (status == nullptr) {
        return;
    }
    if (!Lock(30000)) {
        return;
    }
    status_ = status;
    RecomputeFace();
    Unlock();
}

void Sh1106FacesDisplay::SetEmotion(const char* emotion) {
    if (emotion == nullptr) {
        return;
    }
    if (!Lock(30000)) {
        return;
    }
    ESP_LOGI(TAG, "SetEmotion called: %s", emotion);
    emotion_ = emotion;
    RecomputeFace();
    Unlock();
}

void Sh1106FacesDisplay::SetChatMessage(const char* role, const char* content) {
    /* 这条 OLED 没有独立的文字控件，字幕直接画在表情下面那条文字带上。
     * 中文靠服务器推送的字形（见 AddTextGlyphs），ASCII 用内置字库。 */
    if (content == nullptr) {
        return;
    }
    if (!Lock(30000)) {
        return;
    }
    subtitle_role_ = (role != nullptr) ? role : "";
    subtitle_ = content;
    subtitle_ms_ = esp_timer_get_time() / 1000;
    /* 换新句子时重新开始跑马灯 */
    scroll_text_.clear();
    scroll_offset_ = 0;
    scroll_hold_ = SCROLL_HOLD_FRAMES;
    Unlock();
    ESP_LOGI(TAG, "[%s] %s", role != nullptr ? role : "", content);
}

bool Sh1106FacesDisplay::AddTextGlyphs(const std::vector<TextGlyph>& glyphs, uint8_t bpp) {
    /* 服务器按 text_font_capability 推来的字形（本板子：16px / 4bpp）。
     * 缓存起来，DrawText 时按码点查表 —— 这样不用在固件里塞中文字库。 */
    if (glyphs.empty() || bpp == 0 || bpp > 8) {
        return false;
    }
    if (!Lock(30000)) {
        return false;
    }
    glyph_bpp_ = bpp;
    int added = 0;
    int replaced = 0;
    for (const auto& src : glyphs) {
        if (src.codepoint == 0) {
            continue;
        }
        const uint32_t bytes = ((uint32_t)src.box_w * src.box_h * bpp + 7) / 8;
        CachedGlyph* slot = nullptr;
        for (auto& g : glyphs_) {
            if (g.codepoint == src.codepoint) {
                slot = &g;
                break;
            }
        }
        if (slot == nullptr) {
            if ((int)glyphs_.size() >= GLYPH_CACHE_MAX) {
                continue; /* 缓存满了就不再收，避免无限吃内存 */
            }
            glyphs_.emplace_back();
            slot = &glyphs_.back();
            added++;
        } else {
            replaced++;
        }
        if (slot->bitmap != nullptr && slot->bytes < bytes) {
            heap_caps_free(slot->bitmap);
            slot->bitmap = nullptr;
        }
        if (slot->bitmap == nullptr && bytes > 0) {
            slot->bitmap = GlyphAlloc(bytes);
        }
        if (slot->bitmap != nullptr && bytes > 0) {
            memcpy(slot->bitmap, src.bitmap.data(), bytes);
        }
        slot->codepoint = src.codepoint;
        slot->adv_w = src.adv_w;
        slot->ofs_x = src.ofs_x;
        slot->ofs_y = src.ofs_y;
        slot->box_w = src.box_w;
        slot->box_h = src.box_h;
        slot->bytes = bytes;
    }
    glyphs_received_ += glyphs.size();
    const size_t total = glyphs_.size();
    Unlock();

    ESP_LOGI(TAG, "收到字形推送 %u 个（bpp=%u，新增 %d / 更新 %d），缓存共 %u 个，累计 %u 个",
             (unsigned)glyphs.size(), (unsigned)bpp, added, replaced, (unsigned)total,
             (unsigned)glyphs_received_);
    return true;
}

void Sh1106FacesDisplay::ClearTextGlyphs() {
    if (!Lock(30000)) {
        return;
    }
    for (auto& g : glyphs_) {
        if (g.bitmap != nullptr) {
            heap_caps_free(g.bitmap);
        }
    }
    glyphs_.clear();
    Unlock();
    ESP_LOGI(TAG, "字形缓存已清空");
}

void Sh1106FacesDisplay::SetPowerSaveMode(bool on) {
    if (!Lock(30000)) {
        return;
    }
    power_save_ = on;
    RecomputeFace();
    Unlock();
}

void Sh1106FacesDisplay::RecomputeFace() {
    // 省电模式：显示打盹脸（动画任务会关掉屏幕省电）
    if (power_save_) {
        face_ = FACE_IDLE_SLEEPY;
        return;
    }

    // 交互状态优先：聆听 / 说话 / 连接
    if (status_ == Lang::Strings::LISTENING) {
        face_ = FACE_WAKE_LISTEN;
        return;
    }
    if (status_ == Lang::Strings::SPEAKING) {
        face_ = FACE_WAKE_TALK;
        return;
    }
    if (status_ == Lang::Strings::CONNECTING) {
        face_ = FACE_THINKING;
        return;
    }

    // 服务器下发的表情
    face_kind_t prev = face_;
    if (emotion_ == "sleepy" || emotion_ == "tired") {
        face_ = FACE_IDLE_SLEEPY;
    } else if (emotion_ == "yawn") {
        face_ = FACE_SLEEPY_YAWN;
    } else if (emotion_ == "love" || emotion_ == "in_love") {
        face_ = FACE_LOVE;
    } else if (emotion_ == "thinking") {
        face_ = FACE_THINKING;
    } else if (emotion_ == "laughing" || emotion_ == "happy" || emotion_ == "excited" ||
               emotion_ == "ok") {
        face_ = FACE_WAKE_EXCITED;
    } else if (emotion_ == "surprised" || emotion_ == "fearful" || emotion_ == "dizzy") {
        face_ = FACE_SHOCKED;
    } else if (emotion_ == "sad" || emotion_ == "crying") {
        face_ = FACE_SAD;
    } else if (emotion_ == "angry") {
        face_ = FACE_ANGRY;
    } else if (emotion_ == "winking") {
        face_ = FACE_WINK;
    } else if (emotion_ == "cool") {
        face_ = FACE_COOL;
    } else if (emotion_ == "confused") {
        face_ = FACE_CONFUSED;
    } else if (emotion_ == "embarrassed") {
        face_ = FACE_EMBARRASSED;
    } else if (emotion_ == "delicious") {
        face_ = FACE_DELICIOUS;
    } else if (emotion_ == "kissy") {
        face_ = FACE_KISSY;
    } else if (emotion_ == "relaxed") {
        face_ = FACE_RELAXED;
    } else if (emotion_ == "confident") {
        face_ = FACE_CONFIDENT;
    } else if (emotion_ == "silly") {
        face_ = FACE_SILLY;
    } else if (emotion_ == "neutral") {
        face_ = FACE_NEUTRAL;
    } else if (emotion_ == "robot_2") {
        face_ = FACE_ROBOT;
    } else {
        face_ = FACE_IDLE_HAPPY;  // 其它未收录的表情
    }
    if (prev != face_) {
        ESP_LOGI(TAG, "RecomputeFace: emotion=%s -> face=%d", emotion_.c_str(), (int)face_);
    }
}

/* ==================== 文字带（下面的时间 / 字幕） ==================== */

/*
 * 取字形。**顺序很重要**：
 *
 *   1) 内置 ASCII（数字/冒号）—— 时钟必须清晰且不依赖网络
 *   2) 内置 GB2312 中文（7445 字）—— 原生 1bpp 点阵，专为黑白屏做的，**最清晰**
 *   3) 服务器推送的字形 —— 它是 4bpp 抗锯齿字模，二值化后细笔画容易断、发糊，
 *      所以只用来兜住 GB2312 之外的字（繁体、生僻字、emoji）
 *
 * 之前把服务器字形放在最前面，结果大部分常用字都用抗锯齿字模二值化，看着"糊"；
 * 现在常用字统一走原生点阵，整屏字体风格一致且锐利。
 */
bool Sh1106FacesDisplay::LookupGlyph(uint32_t codepoint, const uint8_t** bitmap, uint8_t* bpp,
                                     int* ofs_x, int* ofs_y, int* box_w, int* box_h,
                                     int* adv_px) const {
    /* 1) 内置 ASCII 字库（原生 1bpp） */
    if (codepoint >= 0x20 && codepoint <= 0x7E) {
        for (int i = 0; i < TINY_ASCII_GLYPH_COUNT; ++i) {
            const tiny_ascii_glyph_t& a = TINY_ASCII_GLYPHS[i];
            if (a.code == codepoint) {
                *bitmap = &TINY_ASCII_BLOB[a.off];
                *bpp = 1;
                *ofs_x = a.ofs_x;
                *ofs_y = a.ofs_y;
                *box_w = a.box_w;
                *box_h = a.box_h;
                *adv_px = (a.adv_w + 8) / 16;
                return true;
            }
        }
    }

    /* 2) 内置中文兜底字库（GB2312 全字集，固定 16x16 字格，二分查找） */
    if (codepoint >= 0x80 && codepoint <= 0xFFFF) {
        int lo = 0;
        int hi = TINY_CJK_COUNT - 1;
        while (lo <= hi) {
            const int mid = (lo + hi) / 2;
            const uint16_t c = TINY_CJK_INDEX[mid].cp;
            if (c == (uint16_t)codepoint) {
                *bitmap = &TINY_CJK_BLOB[TINY_CJK_INDEX[mid].off];
                *bpp = 1;
                *ofs_x = 0;
                *ofs_y = TINY_CJK_OFS_Y;
                *box_w = TINY_CJK_CELL_W;
                *box_h = TINY_CJK_CELL_H;
                *adv_px = TINY_CJK_ADV_16 / 16;
                return true;
            }
            if (c < (uint16_t)codepoint) {
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }
    }

    /* 3) 服务器推送的字形（最后兜底：GB2312 之外的字） */
    for (const auto& g : glyphs_) {
        if (g.codepoint == codepoint) {
            *bitmap = g.bitmap;
            *bpp = glyph_bpp_;
            *ofs_x = g.ofs_x;
            *ofs_y = g.ofs_y;
            *box_w = g.box_w;
            *box_h = g.box_h;
            *adv_px = (int)((g.adv_w + 8) / 16); /* adv_w 是 1/16 px */
            return true;
        }
    }
    return false;
}

void Sh1106FacesDisplay::DrawGlyph(const uint8_t* bitmap, uint8_t bpp, int ofs_x, int ofs_y,
                                   int box_w, int box_h, int pen_x, int baseline) {
    if (bitmap == nullptr || box_w <= 0 || box_h <= 0) {
        return;
    }
    /* LVGL 语义：ofs_y 是"基线 → 字形盒底部"的距离，向上为正 */
    const int top = baseline - box_h - ofs_y;
    const int left = pen_x + ofs_x;
    const int stride = (box_w * bpp + 7) / 8;
    for (int y = 0; y < box_h; ++y) {
        if (top + y < 0 || top + y >= FACE_HEIGHT) {
            continue;
        }
        const uint8_t* row = bitmap + (size_t)y * stride;
        for (int x = 0; x < box_w; ++x) {
            if (left + x < 0 || left + x >= SH1106_WIDTH) {
                continue;
            }
            int v = 0;
            if (bpp == 1) {
                v = ((row[x >> 3] >> (7 - (x & 7))) & 1) ? 255 : 0;
            } else if (bpp == 2) {
                v = ((row[x >> 2] >> (6 - 2 * (x & 3))) & 0x03) * 85;
            } else if (bpp == 4) {
                const uint8_t byte = row[x >> 1];
                v = ((x & 1) ? (byte & 0x0F) : (byte >> 4)) * 17;
            } else {
                v = row[x];
            }
            /* 单色屏的二值化阈值。
             * 服务器字形是 4bpp 抗锯齿的，中文细笔画灰度常只有 40~60%，
             * 用 128 会把整条笔画切掉（字就断了、发糊）。降到 90 能把
             * 细笔画救回来，又不会把笔画糊成一坨。 */
            if (v >= 90) {
                face_set_pixel(fb_, left + x, top + y, true);
            }
        }
    }
}

void Sh1106FacesDisplay::DrawText(const std::string& text, int pen_x, int baseline) {
    const char* p = text.c_str();
    int pen = pen_x;
    while (*p != 0) {
        if (pen > SH1106_WIDTH + 16) {
            break; /* 已经画到屏幕右边外面了 */
        }
        uint32_t cp = 0;
        const int n = Utf8Decode(p, &cp);
        if (n <= 0) {
            break;
        }
        p += n;
        const uint8_t* bm = nullptr;
        uint8_t bpp = 1;
        int ox = 0, oy = 0, bw = 0, bh = 0, adv = 0;
        if (LookupGlyph(cp, &bm, &bpp, &ox, &oy, &bw, &bh, &adv)) {
            DrawGlyph(bm, bpp, ox, oy, bw, bh, pen, baseline);
            pen += adv;
        } else if (cp > 0x7F) {
            /* 缺字形：画一个小空心方块，并记下是哪个字（服务器没推 + 兜底字库也没有，
             * 通常是繁体字、生僻字或 emoji） */
            static uint32_t s_missing_logged = 0;
            if (s_missing_logged < 12) {
                s_missing_logged++;
                ESP_LOGW(TAG, "缺字形 U+%04X：服务器未推送，内置 GB2312 兜底字库也没有",
                         (unsigned)cp);
            }
            face_fill_rect(fb_, pen + 1, baseline - 12, pen + 13, baseline - 1, true);
            face_fill_rect(fb_, pen + 3, baseline - 10, pen + 11, baseline - 3, false);
            pen += 16;
        } else {
            pen += 8;
        }
    }
}

int Sh1106FacesDisplay::MeasureText(const std::string& text) const {
    const char* p = text.c_str();
    int pen = 0;
    while (*p != 0) {
        uint32_t cp = 0;
        const int n = Utf8Decode(p, &cp);
        if (n <= 0) {
            break;
        }
        p += n;
        const uint8_t* bm = nullptr;
        uint8_t bpp = 1;
        int ox = 0, oy = 0, bw = 0, bh = 0, adv = 0;
        if (LookupGlyph(cp, &bm, &bpp, &ox, &oy, &bw, &bh, &adv)) {
            pen += adv;
        } else if (cp > 0x7F) {
            pen += 16;
        } else {
            pen += 8;
        }
    }
    return pen;
}

void Sh1106FacesDisplay::ClearTextStrip() {
    face_reset_transform(); /* 文字不参与表情的缩放 */
    for (int y = TEXT_STRIP_TOP; y < FACE_HEIGHT; ++y) {
        for (int x = 0; x < SH1106_WIDTH; ++x) {
            face_set_pixel(fb_, x, y, false);
        }
    }
    /* 顺手画一条 1px 分隔线，让"表情区 / 文字区"看起来更精致 */
    for (int x = 0; x < SH1106_WIDTH; ++x) {
        face_set_pixel(fb_, x, TEXT_STRIP_TOP - 1, true);
    }
}

bool Sh1106FacesDisplay::WantsSubtitle() const {
    if (subtitle_.empty()) {
        return false;
    }
    if (status_ == Lang::Strings::SPEAKING || status_ == Lang::Strings::LISTENING) {
        return true;
    }
    /* 刚收到的消息再显示一会儿（例如开机/联网的系统播报） */
    const int64_t now_ms = esp_timer_get_time() / 1000;
    return (now_ms - subtitle_ms_) < SUBTITLE_LINGER_MS;
}

std::string Sh1106FacesDisplay::ComposeStripText() {
    if (WantsSubtitle()) {
        return subtitle_;
    }
    /* 没在说话：显示时间。系统时间由服务器在 OTA 配置里下发（ota.cc 会 settimeofday），
     * 没同步上就显示 --:--。 */
    const time_t now = time(nullptr);
    struct tm tm_now = {};
    localtime_r(&now, &tm_now);
    if (tm_now.tm_year + 1900 >= 2025) {
        char buf[16];
        strftime(buf, sizeof(buf), "%H:%M", &tm_now);
        return std::string(buf);
    }
    return std::string("--:--");
}

void Sh1106FacesDisplay::AnimTask(void* arg) {
    auto* self = static_cast<Sh1106FacesDisplay*>(arg);
    TickType_t last_wake = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(ANIM_PERIOD_MS);
    bool prev_power_save = false;

    for (;;) {
        face_kind_t face = FACE_IDLE_HAPPY;
        bool power_save = false;
        std::string strip;
        if (xSemaphoreTake(self->mutex_, pdMS_TO_TICKS(1000)) == pdTRUE) {
            face = self->face_;
            power_save = self->power_save_;
            /* 时间/字幕要读 status_ 和 subtitle_，所以在锁里算好再放开 */
            strip = self->ComposeStripText();
            xSemaphoreGive(self->mutex_);
        }

        // 省电模式：关屏并慢速空转
        if (power_save) {
            if (!prev_power_save && self->oled_.dev != nullptr) {
                sh1106_set_display(&self->oled_, false);
            }
            prev_power_save = true;
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }

        if (prev_power_save && self->oled_.dev != nullptr) {
            sh1106_set_display(&self->oled_, true);
        }
        prev_power_save = false;

        // 只有动画任务会碰 fb_ 和 I2C，避免跨任务竞争
        /* 表情：等比缩小到上半部分，给下面的文字带让出 18px */
        face_set_transform(FACE_SCALE, FACE_OFF_X, 0);
        face_draw(self->fb_, face, self->frame_);
        face_reset_transform();

        /* 文字带：没说话显示时间，说话显示字幕；太长就跑马灯 */
        self->ClearTextStrip();
        if (!strip.empty()) {
            if (strip != self->scroll_text_) {
                self->scroll_text_ = strip;
                self->scroll_offset_ = 0;
                self->scroll_hold_ = SCROLL_HOLD_FRAMES;
                self->scroll_tick_ = 0;
            }
            const int text_w = self->MeasureText(strip);
            if (text_w <= SH1106_WIDTH) {
                self->DrawText(strip, (SH1106_WIDTH - text_w) / 2, TEXT_BASELINE);
            } else {
                if (self->scroll_hold_ > 0) {
                    self->scroll_hold_--;
                } else if (++self->scroll_tick_ >= SCROLL_FRAMES_PER_PX) {
                    self->scroll_tick_ = 0;
                    if (++self->scroll_offset_ > text_w + SCROLL_GAP_PX) {
                        self->scroll_offset_ = 0;
                    }
                }
                self->DrawText(strip, -self->scroll_offset_, TEXT_BASELINE);
            }
        }
        self->frame_++;
        if (self->oled_.dev != nullptr) {
            sh1106_update(&self->oled_, self->fb_);
        }
        vTaskDelayUntil(&last_wake, period);
    }
}
