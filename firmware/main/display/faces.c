#include "faces.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* 基础绘图原语（页序 framebuffer）                                    */
/*                                                                     */
/* 约定：on=true 表示 OLED 点亮（白色），on=false 表示熄灭（黑色）。    */
/* 本文件采用 Espressif Emote Pack 的极简风格：                         */
/*   白描的眼睛 + 嘴巴直接画在黑色背景上，不画脸的轮廓。               */
/* ------------------------------------------------------------------ */

static inline bool in_bounds(int x, int y)
{
    return x >= 0 && x < FACE_WIDTH && y >= 0 && y < FACE_HEIGHT;
}

/*
 * 全局仿射变换（等比缩放 + 平移）。
 *
 * 用途：整块 OLED 是 128x64，而我们要在**下面留一条文字带**显示时间/字幕，
 * 所以表情必须缩小。表情的所有画法（眼睛、嘴巴、圆弧、爱心……）最终都汇入
 * face_set_pixel()，因此**只在这一处做变换**就能把 22 种表情整体缩放，
 * 不必逐个改表情函数，而且几何是重新算出来的（比位图缩放清晰）。
 *
 * 变换在输出坐标上做：dest = off + round(src * scale)。
 * scale < 1 时多个源像素落到同一目标像素，相当于"或"叠加，线不会断。
 */
static float s_scale = 1.0f;
static int s_off_x = 0;
static int s_off_y = 0;

void face_set_transform(float scale, int off_x, int off_y)
{
    s_scale = (scale > 0.05f) ? scale : 1.0f;
    s_off_x = off_x;
    s_off_y = off_y;
}

void face_reset_transform(void)
{
    s_scale = 1.0f;
    s_off_x = 0;
    s_off_y = 0;
}

void face_clear(uint8_t *fb)
{
    memset(fb, 0x00, (FACE_HEIGHT / 8) * FACE_WIDTH);
}

void face_set_pixel(uint8_t *fb, int x, int y, bool on)
{
    if (s_scale != 1.0f || s_off_x != 0 || s_off_y != 0) {
        x = s_off_x + (int)lroundf((float)x * s_scale);
        y = s_off_y + (int)lroundf((float)y * s_scale);
    }
    if (!in_bounds(x, y)) {
        return;
    }
    uint8_t *p = &fb[(y >> 3) * FACE_WIDTH + x];
    if (on) {
        *p |= (uint8_t)(1u << (y & 7));
    } else {
        *p &= (uint8_t)~(1u << (y & 7));
    }
}

void face_fill_rect(uint8_t *fb, int x0, int y0, int x1, int y1, bool on)
{
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            face_set_pixel(fb, x, y, on);
        }
    }
}

void face_fill_circle(uint8_t *fb, int cx, int cy, int r, bool on)
{
    if (r < 0) return;
    for (int dy = -r; dy <= r; dy++) {
        int dx = (int)sqrtf((float)(r * r - dy * dy));
        for (int x = cx - dx; x <= cx + dx; x++) {
            face_set_pixel(fb, x, cy + dy, on);
        }
    }
}

void face_outline_circle(uint8_t *fb, int cx, int cy, int r, bool on)
{
    if (r < 0) return;
    int x = r, y = 0;
    int err = 1 - r;
    while (x >= y) {
        face_set_pixel(fb, cx + x, cy + y, on);
        face_set_pixel(fb, cx + y, cy + x, on);
        face_set_pixel(fb, cx - y, cy + x, on);
        face_set_pixel(fb, cx - x, cy + y, on);
        face_set_pixel(fb, cx - x, cy - y, on);
        face_set_pixel(fb, cx - y, cy - x, on);
        face_set_pixel(fb, cx + y, cy - x, on);
        face_set_pixel(fb, cx + x, cy - y, on);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

/* 画圆弧（a0/a1 为角度制，0°=右，90°=下，180°=左，270°=上） */
void face_draw_arc(uint8_t *fb, int cx, int cy, int r, float a0, float a1, int thickness, bool on)
{
    if (r <= 0 || thickness <= 0) return;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 > r * r) continue;
            int d = (int)sqrtf((float)d2);
            if (d < r - thickness + 1) continue;
            float ang = atan2f((float)dy, (float)dx) * 180.0f / (float)M_PI;
            if (ang < 0) ang += 360.0f;
            if (ang >= a0 && ang <= a1) {
                face_set_pixel(fb, cx + dx, cy + dy, on);
            }
        }
    }
}

/* 画扇形（填充的饼状区域） */
void face_fill_sector(uint8_t *fb, int cx, int cy, int r, float a0, float a1, bool on)
{
    if (r <= 0) return;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy > r * r) continue;
            float ang = atan2f((float)dy, (float)dx) * 180.0f / (float)M_PI;
            if (ang < 0) ang += 360.0f;
            if (ang >= a0 && ang <= a1) {
                face_set_pixel(fb, cx + dx, cy + dy, on);
            }
        }
    }
}

/* 画爱心：上边两个圆 + 下边一个三角形 */
void face_draw_heart(uint8_t *fb, int cx, int cy, int size, bool on)
{
    if (size < 2) return;
    int r = size / 2;                 /* 每个圆瓣半径 */
    face_fill_circle(fb, cx - r, cy - r, r, on);
    face_fill_circle(fb, cx + r, cy - r, r, on);
    for (int y = cy - r; y <= cy + r; y++) {
        int half = (int)((float)size * (float)(cy + r - y) / (float)(2 * r) + 0.5f);
        for (int x = cx - half; x <= cx + half; x++) {
            face_set_pixel(fb, x, y, on);
        }
    }
}

/* ------------------------------------------------------------------ */
/* 新增原语                                                            */
/* ------------------------------------------------------------------ */

/* 实心椭圆（白描眼睛用） */
static void fill_ellipse(uint8_t *fb, int cx, int cy, int rx, int ry, bool on)
{
    if (rx <= 0 || ry <= 0) return;
    for (int dy = -ry; dy <= ry; dy++) {
        int dx = (int)((float)rx * sqrtf(1.0f - (float)(dy * dy) / (float)(ry * ry)));
        for (int x = cx - dx; x <= cx + dx; x++) {
            face_set_pixel(fb, x, cy + dy, on);
        }
    }
}

/* 粗线：沿线段打点画圆，得到带厚度的斜线（生气眉 / Zzz 用） */
static void thick_line(uint8_t *fb, int x0, int y0, int x1, int y1, int thickness, bool on)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int cx = x0, cy = y0;
    int half = thickness > 1 ? thickness / 2 : 1;
    for (;;) {
        face_fill_circle(fb, cx, cy, half, on);
        if (cx == x1 && cy == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; cx += sx; }
        if (e2 <= dx) { err += dx; cy += sy; }
    }
}

/* ------------------------------------------------------------------ */
/* 眼睛 / 嘴巴 部件（全部白描，on=true）                                */
/* ------------------------------------------------------------------ */

/* 眼睛中心（相对 128x64 屏） */
#define EYE_L_X 46
#define EYE_R_X 82
#define EYE_Y   26
#define EYE_RX  8
#define EYE_RY  10

/* 睁眼：白色椭圆 */
static void eye_open(uint8_t *fb, int cx, int cy, int rx, int ry)
{
    fill_ellipse(fb, cx, cy, rx, ry, true);
}

/* 闭眼：白色横线 */
static void eye_closed_line(uint8_t *fb, int cx, int cy)
{
    face_fill_rect(fb, cx - 7, cy - 1, cx + 7, cy + 1, true);
}

/* 闭眼 / 满足（眯眯眼）：上弧线 "∩" */
static void eye_closed_arc(uint8_t *fb, int cx, int cy, int r)
{
    face_draw_arc(fb, cx, cy, r, 180.0f, 360.0f, 3, true);
}

/* 下垂（难过）眼：下弧线 "∪" */
static void eye_sad_arc(uint8_t *fb, int cx, int cy, int r)
{
    face_draw_arc(fb, cx, cy, r, 0.0f, 180.0f, 3, true);
}

/* 微笑嘴：下弧线 "∪" */
static void mouth_smile(uint8_t *fb, int cx, int cy, int r)
{
    face_draw_arc(fb, cx, cy, r, 20.0f, 160.0f, 3, true);
}

/* 难过嘴：上弧线 "∩" */
static void mouth_frown(uint8_t *fb, int cx, int cy, int r)
{
    face_draw_arc(fb, cx, cy, r, 180.0f, 360.0f, 3, true);
}

/* 小 "o" 嘴 */
static void mouth_o(uint8_t *fb, int cx, int cy, int r)
{
    face_fill_circle(fb, cx, cy, r, true);
}

/* 大笑 / 说话张开的嘴：白色椭圆 */
static void mouth_open(uint8_t *fb, int cx, int cy, int rx, int ry)
{
    fill_ellipse(fb, cx, cy, rx, ry, true);
}

/* 字母 Z（打盹的 Zzz） */
static void draw_z(uint8_t *fb, int x, int y, int s)
{
    thick_line(fb, x, y, x + s, y, 2, true);
    thick_line(fb, x + s, y, x, y + s, 2, true);
    thick_line(fb, x, y + s, x + s, y + s, 2, true);
}

/* ------------------------------------------------------------------ */
/* 新增部件（新表情共用，均为白描 + 局部挖黑）                          */
/* ------------------------------------------------------------------ */

/* 墨镜镜片：白色实心椭圆外框 + 内部挖黑 + 一抹随帧滑动的高光 */
static void shade_lens(uint8_t *fb, int cx, int cy, int rx, int ry, int glint_dx)
{
    fill_ellipse(fb, cx, cy, rx, ry, true);
    fill_ellipse(fb, cx, cy, rx - 2, ry - 2, false);
    thick_line(fb, cx + glint_dx - 4, cy + 2, cx + glint_dx + 1, cy - 3, 2, true);
}

/* 脸颊红晕：三条平行斜线（害羞用） */
static void blush_marks(uint8_t *fb, int cx, int cy)
{
    for (int i = 0; i < 3; i++) {
        int x = cx - 6 + i * 6;
        thick_line(fb, x, cy + 4, x + 3, cy - 4, 2, true);
    }
}

/* 方形眼（机器人用）：方框 + 会左右扫动的方形眼珠 */
static void eye_square(uint8_t *fb, int cx, int cy, int r, int pupil_dx)
{
    face_fill_rect(fb, cx - r, cy - r, cx + r, cy + r, true);
    face_fill_rect(fb, cx - r + 2, cy - r + 2, cx + r - 2, cy + r - 2, false);
    face_fill_rect(fb, cx + pupil_dx - 2, cy - 2, cx + pupil_dx + 2, cy + 2, true);
}

/* 问号（困惑用）：上弧 + 短竖 + 一点 */
static void draw_question(uint8_t *fb, int cx, int cy)
{
    face_draw_arc(fb, cx, cy, 5, 180.0f, 340.0f, 2, true);
    thick_line(fb, cx + 3, cy + 1, cx, cy + 4, 2, true);
    face_fill_circle(fb, cx, cy + 8, 1, true);
}

/* 舌头：白色椭圆 + 中间一道黑缝 */
static void draw_tongue(uint8_t *fb, int cx, int cy, int rx, int ry)
{
    fill_ellipse(fb, cx, cy, rx, ry, true);
    for (int y = cy - ry + 1; y <= cy + ry - 2; y++) {
        face_set_pixel(fb, cx, y, false);
    }
}

/* 噘起的嘴唇：白色椭圆环 + 中间挖黑（亲亲用） */
static void lips_kiss(uint8_t *fb, int cx, int cy)
{
    fill_ellipse(fb, cx, cy, 8, 5, true);
    fill_ellipse(fb, cx, cy, 6, 3, false);
}

/* ------------------------------------------------------------------ */
/* 表情绘制                                                            */
/* ------------------------------------------------------------------ */

/* 待机：平静微笑，每 3 秒眨一次眼，偶尔（每 9 秒）眨眼卖萌 */
void face_draw_idle(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    /* ~30 FPS：9 秒循环 = 270 帧，每 3 秒眨眼（90 帧），眨眼持续约 2 帧 */
    uint32_t t = frame % 270;
    bool blink = (frame % 90) >= 88;
    bool wink = (t >= 180 && t < 189);        /* 循环后半段左眼卖萌眨眼 */

    if (blink) {
        eye_closed_line(fb, EYE_L_X, EYE_Y);
        eye_closed_line(fb, EYE_R_X, EYE_Y);
    } else {
        eye_open(fb, EYE_L_X, EYE_Y, EYE_RX, EYE_RY);
        eye_open(fb, EYE_R_X, EYE_Y, EYE_RX, EYE_RY);
        if (wink) {
            eye_closed_line(fb, EYE_L_X, EYE_Y);
        }
    }
    mouth_smile(fb, 64, 47, 13);
}

/* 待机：打盹，双眼闭成弧线，小嘴微张，头顶飘 Zzz */
void face_draw_sleepy(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);
    eye_closed_arc(fb, EYE_L_X, EYE_Y, 7);
    eye_closed_arc(fb, EYE_R_X, EYE_Y, 7);
    mouth_o(fb, 64, 47, 3);

    /* Zzz 随帧上下轻微浮动 */
    int bob = (int)((frame / 6) % 2);
    draw_z(fb, 96, 6 - bob, 7);
    draw_z(fb, 106, 2 - bob, 9);
}

/* 唤醒：兴奋，眯眯眼 + 张嘴大笑（嘴巴随帧张合） */
void face_draw_excited(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    /* 满足的眯眯眼 "∩" */
    eye_closed_arc(fb, EYE_L_X, EYE_Y, 9);
    eye_closed_arc(fb, EYE_R_X, EYE_Y, 9);

    /* 大笑嘴巴：随帧在大小之间切换 */
    int ry = 5 + (int)(frame % 4);
    mouth_open(fb, 64, 47, 11, ry);
}

/* 唤醒：认真聆听，眼睛轻微上下，小嘴一张一合 */
void face_draw_listen(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    int lift = ((frame / 6) % 2) == 0 ? 0 : -1;
    eye_open(fb, EYE_L_X, EYE_Y + lift, EYE_RX, EYE_RY);
    eye_open(fb, EYE_R_X, EYE_Y + lift, EYE_RX, EYE_RY);

    int mr = 3 + (int)(frame % 3);
    mouth_o(fb, 64, 47, mr);
}

/* 唤醒：说话，嘴巴在 "扁笑" 和 "大张" 之间切换 */
void face_draw_talk(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    eye_open(fb, EYE_L_X, EYE_Y, EYE_RX, EYE_RY);
    eye_open(fb, EYE_R_X, EYE_Y, EYE_RX, EYE_RY);

    if ((frame / 3) % 2 == 0) {
        mouth_smile(fb, 64, 47, 12);
    } else {
        int ry = 6 + (int)(frame % 3);
        mouth_open(fb, 64, 48, 8, ry);
    }
}

/* 思考：双眼偏向一侧，一只眼眯起，嘴歪到一边 */
void face_draw_thinking(uint8_t *fb, uint32_t frame)
{
    (void)frame;
    face_clear(fb);

    /* 眼睛整体向右上偏移，看向一侧 */
    int ox = 5, oy = -3;
    eye_open(fb, EYE_L_X + ox - 2, EYE_Y + oy, 6, 9);
    eye_closed_arc(fb, EYE_R_X + ox + 2, EYE_Y + oy, 7);

    /* 嘴歪到右边 */
    mouth_smile(fb, 72, 48, 8);
}

/* 爱心眼：双眼变成白色爱心 */
void face_draw_love(uint8_t *fb, uint32_t frame)
{
    (void)frame;
    face_clear(fb);

    face_draw_heart(fb, EYE_L_X, EYE_Y + 1, 12, true);
    face_draw_heart(fb, EYE_R_X, EYE_Y + 1, 12, true);

    mouth_smile(fb, 64, 47, 13);
}

/* 生气：白色斜眉 "\\ /"，向下抿嘴 */
void face_draw_angry(uint8_t *fb, uint32_t frame)
{
    (void)frame;
    face_clear(fb);

    /* 斜眉：外高内低，形成 "\\ /" */
    thick_line(fb, 37, 20, 55, 28, 5, true);
    thick_line(fb, 91, 20, 73, 28, 5, true);

    /* 愤怒的眼睛（小白点） */
    face_fill_circle(fb, 46, 36, 3, true);
    face_fill_circle(fb, 82, 36, 3, true);

    /* 抿嘴 */
    mouth_frown(fb, 64, 52, 11);
}

/* 难过：下垂眼 + 眼泪 + 向下撇嘴 */
void face_draw_sad(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    eye_sad_arc(fb, EYE_L_X, EYE_Y, 7);
    eye_sad_arc(fb, EYE_R_X, EYE_Y, 7);

    /* 眼泪：随帧往下滴 */
    int drop = (int)(frame / 8) % 3;
    fill_ellipse(fb, EYE_L_X - 2, EYE_Y + 12 + drop, 2, 3, true);
    fill_ellipse(fb, EYE_R_X + 2, EYE_Y + 12 + drop, 2, 3, true);

    mouth_frown(fb, 64, 52, 11);
}

/* 惊讶：大眼睛 + 大 "o" 嘴 */
void face_draw_shocked(uint8_t *fb, uint32_t frame)
{
    (void)frame;
    face_clear(fb);

    eye_open(fb, EYE_L_X, EYE_Y, EYE_RX + 1, EYE_RY + 1);
    eye_open(fb, EYE_R_X, EYE_Y, EYE_RX + 1, EYE_RY + 1);

    mouth_o(fb, 64, 48, 6);
}

/* 眨眼卖萌：一只眼睁大（每 3 秒眨一次），另一只眯成 "∩" */
void face_draw_wink(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    /* 睁着的那只眼保持与待机相同的眨眼节奏 */
    if ((frame % 90) >= 88) {
        eye_closed_line(fb, EYE_L_X, EYE_Y);
    } else {
        eye_open(fb, EYE_L_X, EYE_Y, EYE_RX, EYE_RY);
    }
    /* 另一只眼一直眯着 */
    eye_closed_arc(fb, EYE_R_X, EYE_Y, 8);

    /* 俏皮的嘴角：随帧左右各偏一点 */
    if ((frame / 6) % 2 == 0) {
        mouth_smile(fb, 64, 46, 12);
    } else {
        mouth_smile(fb, 68, 47, 12);
    }
}

/* 酷：戴墨镜，镜片高光会滑动，嘴角歪歪地勾着 */
void face_draw_cool(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    /* 高光在镜片内部左右滑动 */
    int glint = (int)((frame / 6) % 4) - 2;

    shade_lens(fb, EYE_L_X, EYE_Y, 13, 9, glint);
    shade_lens(fb, EYE_R_X, EYE_Y, 13, 9, glint);

    /* 镜架：鼻梁 + 两侧镜腿 */
    thick_line(fb, EYE_L_X + 13, EYE_Y - 1, EYE_R_X - 13, EYE_Y - 1, 2, true);
    thick_line(fb, EYE_L_X - 13, EYE_Y - 1, 24, EYE_Y - 4, 2, true);
    thick_line(fb, EYE_R_X + 13, EYE_Y - 1, 104, EYE_Y - 4, 2, true);

    /* 得意的撇嘴 */
    thick_line(fb, 54, 49, 74, 45, 3, true);
}

/* 困惑：一只眼偏向一侧，另一只歪成波浪，右上角冒问号 */
void face_draw_confused(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    /* 左眼：正常但偏斜 */
    eye_open(fb, EYE_L_X - 2, EYE_Y + 1, 6, 8);

    /* 右眼：三条斜线拼成的波浪眼 */
    thick_line(fb, EYE_R_X - 8, EYE_Y + 2, EYE_R_X - 3, EYE_Y - 3, 2, true);
    thick_line(fb, EYE_R_X - 3, EYE_Y - 3, EYE_R_X + 3, EYE_Y + 2, 2, true);
    thick_line(fb, EYE_R_X + 3, EYE_Y + 2, EYE_R_X + 8, EYE_Y - 3, 2, true);

    /* 说不出话的歪嘴 */
    thick_line(fb, 54, 49, 64, 44, 3, true);
    thick_line(fb, 64, 44, 74, 49, 3, true);

    /* 问号随帧上下浮动 */
    int bob = (int)((frame / 6) % 2);
    draw_question(fb, 104, 12 - bob);
}

/* 害羞：闭眼笑 + 两颊红晕，脑袋轻微上下浮动 */
void face_draw_embarrassed(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    int bob = ((frame / 10) % 2) == 0 ? 0 : -1;

    eye_closed_arc(fb, EYE_L_X, EYE_Y + bob, 8);
    eye_closed_arc(fb, EYE_R_X, EYE_Y + bob, 8);

    /* 红晕 */
    blush_marks(fb, 22, 40 + bob);
    blush_marks(fb, 106, 40 + bob);

    mouth_smile(fb, 64, 48, 10);
}

/* 好吃：满足的眯眯眼 + 舔嘴的舌头 + 嘴角流下的口水 */
void face_draw_delicious(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    eye_closed_arc(fb, EYE_L_X, EYE_Y, 9);
    eye_closed_arc(fb, EYE_R_X, EYE_Y, 9);

    /* 微张的嘴 + 伸出的舌头 */
    mouth_open(fb, 64, 44, 9, 5);
    draw_tongue(fb, 64, 50, 4, 3);

    /* 口水：与难过的眼泪同一节奏往下滴 */
    int drop = (int)(frame / 8) % 3;
    fill_ellipse(fb, 76, 42 + drop * 3, 2, 3, true);
}

/* 亲亲：弯弯笑眼 + 噘起的嘴唇 + 飘起的爱心 */
void face_draw_kissy(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    eye_closed_arc(fb, EYE_L_X, EYE_Y, 9);
    eye_closed_arc(fb, EYE_R_X, EYE_Y, 9);

    lips_kiss(fb, 64, 47);

    /* 爱心每 4 帧往上升一点，升到顶就消失（一轮 16 帧） */
    int rise = (int)((frame / 4) % 16);
    if (rise < 12) {
        face_draw_heart(fb, 100, 34 - rise, 8, true);
    }
}

/* 放松：眼睛闭成柔和的浅弧，嘴巴像呼吸一样极轻微地收放 */
void face_draw_relaxed(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    /* 闭着的眼睛：向下的浅弧 */
    face_draw_arc(fb, EYE_L_X, EYE_Y - 2, 9, 25.0f, 155.0f, 2, true);
    face_draw_arc(fb, EYE_R_X, EYE_Y - 2, 9, 25.0f, 155.0f, 2, true);

    /* 每约 2 秒收放一次的浅笑 */
    int breathe = ((frame / 30) % 2) == 0 ? 0 : 1;
    mouth_smile(fb, 64, 46 + breathe, 12 - breathe);
}

/* 自信：压低的眉毛 + 坚定的眼神 + 轻轻一勾的嘴角 */
void face_draw_confident(uint8_t *fb, uint32_t frame)
{
    (void)frame;
    face_clear(fb);

    /* 眉毛：外高内低，比生气平缓 */
    thick_line(fb, 34, 12, 56, 17, 3, true);
    thick_line(fb, 94, 12, 72, 17, 3, true);

    /* 略微压扁的坚定眼睛 */
    eye_open(fb, EYE_L_X, EYE_Y + 2, EYE_RX, EYE_RY - 3);
    eye_open(fb, EYE_R_X, EYE_Y + 2, EYE_RX, EYE_RY - 3);

    /* 一抹上扬的嘴角 */
    thick_line(fb, 52, 50, 66, 47, 3, true);
    thick_line(fb, 66, 47, 76, 43, 3, true);
}

/* 搞怪：一大一小两只眼 + 左右摆动的舌头 */
void face_draw_silly(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    /* 左眼：大圆眼带黑眼珠 */
    fill_ellipse(fb, EYE_L_X, EYE_Y, 8, 8, true);
    face_fill_circle(fb, EYE_L_X - 2, EYE_Y + 2, 3, false);

    /* 右眼：小小的圈圈眼，和左眼明显不搭 */
    face_outline_circle(fb, EYE_R_X, EYE_Y, 5, true);

    /* 咧开的嘴 + 吐出的舌头 */
    mouth_smile(fb, 64, 40, 12);
    int wig = (int)((frame / 4) % 2);
    draw_tongue(fb, 64 + wig * 2, 50, 5, 6);
}

/* 平静：平视的眼睛（慢速眨眼）+ 一条直线的嘴 */
void face_draw_neutral(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    if ((frame % 90) >= 88) {
        eye_closed_line(fb, EYE_L_X, EYE_Y);
        eye_closed_line(fb, EYE_R_X, EYE_Y);
    } else {
        eye_open(fb, EYE_L_X, EYE_Y, EYE_RX, EYE_RY);
        eye_open(fb, EYE_R_X, EYE_Y, EYE_RX, EYE_RY);
    }

    /* 平直的嘴 */
    face_fill_rect(fb, 56, 46, 72, 48, true);
}

/* 机器人：方形眼睛（眼珠会左右扫）+ 栅格嘴 + 头顶天线 */
void face_draw_robot(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    /* 眼珠每 6 帧扫一格 */
    int scan = (int)((frame / 6) % 5) - 2;

    eye_square(fb, EYE_L_X, EYE_Y, 8, scan);
    eye_square(fb, EYE_R_X, EYE_Y, 8, scan);

    /* 天线 */
    thick_line(fb, 64, 12, 64, 5, 2, true);
    face_fill_circle(fb, 64, 3, 2, true);

    /* 栅格嘴：扁方框 + 会滚动的竖线 */
    face_fill_rect(fb, 48, 43, 80, 53, true);
    face_fill_rect(fb, 50, 45, 78, 51, false);
    int roll = (int)((frame / 4) % 6);
    for (int i = 0; i < 4; i++) {
        int x = 54 + roll + i * 6;
        face_fill_rect(fb, x, 45, x, 51, true);
    }
}

/* 困倦打哈欠：沉重的眼皮 + 慢慢张大的嘴 */
void face_draw_sleepy_yawn(uint8_t *fb, uint32_t frame)
{
    face_clear(fb);

    /* 沉重的上眼皮：一条粗横线 + 线下小小的弧 */
    eye_closed_line(fb, EYE_L_X, EYE_Y - 4);
    eye_closed_line(fb, EYE_R_X, EYE_Y - 4);
    face_draw_arc(fb, EYE_L_X, EYE_Y - 4, 8, 20.0f, 160.0f, 2, true);
    face_draw_arc(fb, EYE_R_X, EYE_Y - 4, 8, 20.0f, 160.0f, 2, true);

    /* 哈欠嘴：一张一合（1 秒一轮） */
    int open = 5 + (int)((frame / 6) % 5);
    mouth_open(fb, 64, 46, 8, open);
}

void face_draw(uint8_t *fb, face_kind_t kind, uint32_t frame)
{
    switch (kind) {
    case FACE_IDLE_HAPPY:
        face_draw_idle(fb, frame);
        break;
    case FACE_IDLE_SLEEPY:
        face_draw_sleepy(fb, frame);
        break;
    case FACE_WAKE_EXCITED:
        face_draw_excited(fb, frame);
        break;
    case FACE_WAKE_LISTEN:
        face_draw_listen(fb, frame);
        break;
    case FACE_WAKE_TALK:
        face_draw_talk(fb, frame);
        break;
    case FACE_THINKING:
        face_draw_thinking(fb, frame);
        break;
    case FACE_LOVE:
        face_draw_love(fb, frame);
        break;
    case FACE_ANGRY:
        face_draw_angry(fb, frame);
        break;
    case FACE_SAD:
        face_draw_sad(fb, frame);
        break;
    case FACE_SHOCKED:
        face_draw_shocked(fb, frame);
        break;
    case FACE_WINK:
        face_draw_wink(fb, frame);
        break;
    case FACE_COOL:
        face_draw_cool(fb, frame);
        break;
    case FACE_CONFUSED:
        face_draw_confused(fb, frame);
        break;
    case FACE_EMBARRASSED:
        face_draw_embarrassed(fb, frame);
        break;
    case FACE_DELICIOUS:
        face_draw_delicious(fb, frame);
        break;
    case FACE_KISSY:
        face_draw_kissy(fb, frame);
        break;
    case FACE_RELAXED:
        face_draw_relaxed(fb, frame);
        break;
    case FACE_CONFIDENT:
        face_draw_confident(fb, frame);
        break;
    case FACE_SILLY:
        face_draw_silly(fb, frame);
        break;
    case FACE_NEUTRAL:
        face_draw_neutral(fb, frame);
        break;
    case FACE_ROBOT:
        face_draw_robot(fb, frame);
        break;
    case FACE_SLEEPY_YAWN:
        face_draw_sleepy_yawn(fb, frame);
        break;
    default:
        face_draw_idle(fb, frame);
        break;
    }
}
