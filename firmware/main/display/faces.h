#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FACE_WIDTH   128
#define FACE_HEIGHT  64

/* 表情种类 */
typedef enum {
    FACE_IDLE_HAPPY = 0,  /* 待机：平静微笑（会眨眼 / 偶尔眨眼卖萌） */
    FACE_IDLE_SLEEPY,     /* 待机：打盹 */
    FACE_WAKE_EXCITED,    /* 唤醒：兴奋 */
    FACE_WAKE_LISTEN,     /* 唤醒：认真聆听（嘴巴轻轻动） */
    FACE_WAKE_TALK,       /* 唤醒：说话（嘴巴一开一合） */
    FACE_THINKING,        /* 思考 */
    FACE_LOVE,            /* 爱心眼 */
    FACE_ANGRY,           /* 生气 */
    FACE_SAD,             /* 难过 / 哭泣 */
    FACE_SHOCKED,         /* 惊讶 */
    FACE_WINK,            /* 单眼眨眼卖萌 */
    FACE_COOL,            /* 戴墨镜，得意 */
    FACE_CONFUSED,        /* 困惑（歪眼 + 问号） */
    FACE_EMBARRASSED,     /* 害羞（眯眼笑 + 脸红） */
    FACE_DELICIOUS,       /* 好吃（流口水） */
    FACE_KISSY,           /* 亲亲（噘嘴 + 爱心） */
    FACE_RELAXED,         /* 放松（闭眼浅笑） */
    FACE_CONFIDENT,       /* 自信（压眉 + 勾嘴） */
    FACE_SILLY,           /* 搞怪（大小眼 + 吐舌） */
    FACE_NEUTRAL,         /* 平静（平视 + 直嘴） */
    FACE_ROBOT,           /* 机器人（方眼 + 栅格嘴） */
    FACE_SLEEPY_YAWN,     /* 困倦打哈欠 */
} face_kind_t;

/*
 * 所有绘制函数都直接画到页序 framebuffer 上：
 * fb 指向 FACE_HEIGHT/8 * FACE_WIDTH = 8 * 128 = 1024 字节。
 * frame 为不断递增的帧计数（用于动画）。
 */

void face_clear(uint8_t *fb);

/*
 * 全局仿射变换：dest = (off_x, off_y) + round(src * scale)。
 * 用于把整张 128x64 的表情缩小到屏幕上半部分，下面留一条文字带。
 * 表情的所有画法都汇入 face_set_pixel()，所以设一次就对全部表情生效。
 * 画文字之前记得 face_reset_transform()，否则文字也会被缩放。
 */
void face_set_transform(float scale, int off_x, int off_y);
void face_reset_transform(void);

/* 底层绘图原语（供扩展使用） */
void face_set_pixel(uint8_t *fb, int x, int y, bool on);
void face_fill_rect(uint8_t *fb, int x0, int y0, int x1, int y1, bool on);
void face_fill_circle(uint8_t *fb, int cx, int cy, int r, bool on);
void face_outline_circle(uint8_t *fb, int cx, int cy, int r, bool on);
void face_draw_arc(uint8_t *fb, int cx, int cy, int r, float a0, float a1, int thickness, bool on);
void face_fill_sector(uint8_t *fb, int cx, int cy, int r, float a0, float a1, bool on);
void face_draw_heart(uint8_t *fb, int cx, int cy, int size, bool on);

/* 具体表情 */
void face_draw_idle(uint8_t *fb, uint32_t frame);
void face_draw_sleepy(uint8_t *fb, uint32_t frame);
void face_draw_excited(uint8_t *fb, uint32_t frame);
void face_draw_listen(uint8_t *fb, uint32_t frame);
void face_draw_talk(uint8_t *fb, uint32_t frame);
void face_draw_thinking(uint8_t *fb, uint32_t frame);
void face_draw_love(uint8_t *fb, uint32_t frame);
void face_draw_angry(uint8_t *fb, uint32_t frame);
void face_draw_sad(uint8_t *fb, uint32_t frame);
void face_draw_shocked(uint8_t *fb, uint32_t frame);
void face_draw_wink(uint8_t *fb, uint32_t frame);
void face_draw_cool(uint8_t *fb, uint32_t frame);
void face_draw_confused(uint8_t *fb, uint32_t frame);
void face_draw_embarrassed(uint8_t *fb, uint32_t frame);
void face_draw_delicious(uint8_t *fb, uint32_t frame);
void face_draw_kissy(uint8_t *fb, uint32_t frame);
void face_draw_relaxed(uint8_t *fb, uint32_t frame);
void face_draw_confident(uint8_t *fb, uint32_t frame);
void face_draw_silly(uint8_t *fb, uint32_t frame);
void face_draw_neutral(uint8_t *fb, uint32_t frame);
void face_draw_robot(uint8_t *fb, uint32_t frame);
void face_draw_sleepy_yawn(uint8_t *fb, uint32_t frame);

/* 按种类分发 */
void face_draw(uint8_t *fb, face_kind_t kind, uint32_t frame);

#ifdef __cplusplus
}
#endif
