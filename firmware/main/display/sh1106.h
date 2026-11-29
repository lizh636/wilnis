#pragma once

#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 1.3 寸 OLED (SH1106) 分辨率：128 x 64 */
#define SH1106_WIDTH   128
#define SH1106_HEIGHT  64
#define SH1106_PAGES   (SH1106_HEIGHT / 8)   /* 8 页，每页 8 行 */

/*
 * SH1106 默认 7 位 I2C 地址：
 *   0x3C —— SA0 接地（绝大多数 1.3 寸模块默认）
 *   0x3D —— SA0 接高
 */
#define SH1106_I2C_ADDR  0x3C

/*
 * SH1106 控制器内部 RAM 是 132 列，1.3 寸 128x64 面板可见区域
 * 通常从第 2 列开始，所以写数据前把列地址偏移 2。
 * 如果你的模块画面左右各偏移了 2 个像素，把这里改成 0。
 */
#define SH1106_COL_OFFSET  2

typedef struct {
    i2c_master_bus_handle_t bus;   /* I2C 总线句柄 */
    i2c_master_dev_handle_t dev;   /* I2C 设备句柄 */
} sh1106_handle_t;

/**
 * 初始化 SH1106。
 * @param h       输出句柄
 * @param sda_io  SDA 引脚号
 * @param scl_io  SCL 引脚号
 * @param addr    7 位 I2C 地址
 */
esp_err_t sh1106_init(sh1106_handle_t *h, int sda_io, int scl_io, uint8_t addr, i2c_port_t port);

/**
 * 把整帧 framebuffer 刷到屏幕上。
 * @param fb  指向 SH1106_PAGES * SH1106_WIDTH 字节的缓冲区（页序排列）
 */
esp_err_t sh1106_update(sh1106_handle_t *h, const uint8_t *fb);

/**
 * 设置对比度（0 ~ 255）。
 */
esp_err_t sh1106_set_contrast(sh1106_handle_t *h, uint8_t contrast);

/**
 * 开关显示。
 */
esp_err_t sh1106_set_display(sh1106_handle_t *h, bool on);

#ifdef __cplusplus
}
#endif
