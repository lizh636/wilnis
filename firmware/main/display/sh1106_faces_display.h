#pragma once

#include "display.h"
#include "faces.h"
#include "sh1106.h"

#include <driver/i2c_master.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <cstdint>
#include <string>
#include <vector>

/**
 * 用 SH1106 单色 OLED 显示可爱表情脸的显示实现。
 *
 * 它把“小智”的聊天状态（聆听 / 说话 / 连接 / 待机）和服务器下发的
 * 表情（emotion）映射到 faces.c 里的各种脸，并在一个独立任务里持续
 * 播放眨眼、嘴型开合等动画。
 *
 * 版面（128x64）：
 *   ┌──────────────────────────────┐
 *   │        表情（等比缩小）        │  第 0~45 行
 *   ├──────────────────────────────┤
 *   │  时间 HH:MM  或  说话的字幕    │  第 46~63 行（18 px）
 *   └──────────────────────────────┘
 *
 * 下面这条文字带：
 *   - 没说话时显示服务器下发的当前时间（HH:MM）
 *   - 聆听/说话时显示对应的文字（用户说的 / 小智说的），太长自动跑马灯
 *
 * 中文字形来自服务器推送（glyph_push，16px/4bpp，与 font_noto_sans_basic_16_4
 * 对应）——本地不塞中文字库，见 AddTextGlyphs()。ASCII（数字、冒号）用内置
 * 的 tiny_ascii_font.h，保证没有网络时时钟也能显示。
 */
class Sh1106FacesDisplay : public Display {
public:
    Sh1106FacesDisplay(int sda_io, int scl_io, uint8_t addr, i2c_port_t port);
    ~Sh1106FacesDisplay() override;

    /**
     * 这条 OLED 用的 I2C 总线句柄。
     * 用来让挂在同一组 SDA/SCL 上的其它外设（例如外接 AI 视觉模块）复用这条
     * 总线，而不必再占两个 IO 另开一条。ESP-IDF 的 i2c_master 驱动会自己
     * 处理同一总线上多设备的互斥，只要地址不冲突即可。
     */
    i2c_master_bus_handle_t GetI2cBus() const { return oled_.bus; }

    void SetStatus(const char* status) override;
    void SetEmotion(const char* emotion) override;
    void SetChatMessage(const char* role, const char* content) override;
    void SetPowerSaveMode(bool on) override;

    /** 服务器推送的字形（中文靠这个显示）。返回 true 表示已接收/缓存。 */
    bool AddTextGlyphs(const std::vector<TextGlyph>& glyphs, uint8_t bpp) override;
    void ClearTextGlyphs() override;

private:
    bool Lock(int timeout_ms = 0) override;
    void Unlock() override;

    // 根据 status / emotion / power_save 重新选择当前表情（需持锁调用）
    void RecomputeFace();

    static void AnimTask(void* arg);

    /* ---------------- 文字带 ---------------- */

    /* 一个已缓存的字形。bitmap 的每像素位宽由 glyph_bpp_ 决定，行按字节对齐。 */
    struct CachedGlyph {
        uint32_t codepoint = 0;
        uint32_t adv_w = 0; /* 1/16 px */
        int16_t ofs_x = 0;
        int16_t ofs_y = 0;
        uint16_t box_w = 0;
        uint16_t box_h = 0;
        uint8_t* bitmap = nullptr;
        uint32_t bytes = 0;
    };

    /* 取字形：先查服务器推来的缓存，再退到内置 ASCII 字库。 */
    bool LookupGlyph(uint32_t codepoint, const uint8_t** bitmap, uint8_t* bpp, int* ofs_x,
                     int* ofs_y, int* box_w, int* box_h, int* adv_px) const;

    void DrawGlyph(const uint8_t* bitmap, uint8_t bpp, int ofs_x, int ofs_y, int box_w, int box_h,
                   int pen_x, int baseline);
    void DrawText(const std::string& text, int pen_x, int baseline);
    int MeasureText(const std::string& text) const;
    void ClearTextStrip();

    /* 该显示哪一行字：true=字幕，false=时钟 */
    bool WantsSubtitle() const;
    std::string ComposeStripText();

    sh1106_handle_t oled_{};
    uint8_t fb_[SH1106_PAGES * SH1106_WIDTH];
    SemaphoreHandle_t mutex_ = nullptr;
    TaskHandle_t task_ = nullptr;

    std::string status_;
    std::string emotion_ = "neutral";
    face_kind_t face_ = FACE_IDLE_HAPPY;
    bool power_save_ = false;
    uint32_t frame_ = 0;

    /* 字幕（服务器下发的用户/助手文字） */
    std::string subtitle_;
    std::string subtitle_role_;
    /* 最近一条字幕的时间（ms）：刚来的消息即使不在说话也继续显示一会儿，
     * 这样"网络已连接"这类系统播报也能在 OLED 上看到，而不是立刻被时钟顶掉 */
    int64_t subtitle_ms_ = 0;

    /* 服务器推送的字形缓存 */
    std::vector<CachedGlyph> glyphs_;
    uint8_t glyph_bpp_ = 4;
    uint32_t glyphs_received_ = 0;

    /* 跑马灯状态 */
    std::string scroll_text_;
    int scroll_offset_ = 0;
    int scroll_hold_ = 0;
    int scroll_tick_ = 0;
};
