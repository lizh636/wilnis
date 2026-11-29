#include "sh1106.h"

#include <string.h>
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "sh1106";

/* 单字节命令：控制字节 0x00 + 命令 */
static esp_err_t sh1106_cmd(sh1106_handle_t *h, uint8_t cmd)
{
    uint8_t buf[2] = {0x00, cmd};
    return i2c_master_transmit(h->dev, buf, sizeof(buf), 100);
}

/* 双字节命令：控制字节 0x00 + 命令 + 参数 */
static esp_err_t sh1106_cmd2(sh1106_handle_t *h, uint8_t cmd, uint8_t arg)
{
    uint8_t buf[3] = {0x00, cmd, arg};
    return i2c_master_transmit(h->dev, buf, sizeof(buf), 100);
}

/* 扫描 I2C 总线，把每个有响应的 7 位地址打印出来，方便排查接线 */
static void sh1106_scan_bus(i2c_master_bus_handle_t bus)
{
    int found = 0;
    ESP_LOGI(TAG, "扫描 I2C 总线 (0x08 ~ 0x77) ...");
    for (uint16_t addr = 0x08; addr <= 0x77; addr++) {
        if (i2c_master_probe(bus, addr, 20) == ESP_OK) {
            ESP_LOGI(TAG, "发现 I2C 设备：0x%02X", (unsigned)addr);
            found++;
        }
    }
    if (found == 0) {
        ESP_LOGW(TAG, "未发现任何 I2C 设备！");
    } else {
        ESP_LOGI(TAG, "扫描完成，共发现 %d 个设备", found);
    }
}

esp_err_t sh1106_init(sh1106_handle_t *h, int sda_io, int scl_io, uint8_t addr, i2c_port_t port)
{
    if (h == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* ---- 配置并创建 I2C 主总线 ---- */
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = port,
        .sda_io_num = sda_io,
        .scl_io_num = scl_io,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,   /* 打开内部上拉，增强抗干扰 */
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &h->bus), TAG, "i2c_new_master_bus 失败");

    /* ---- 先扫描总线，看看有没有设备、地址是多少 ---- */
    sh1106_scan_bus(h->bus);

    /* ---- 自动识别地址：配置的地址没响应就试另一个（0x3C <-> 0x3D）---- */
    if (i2c_master_probe(h->bus, addr, 50) != ESP_OK) {
        uint8_t alt = (addr == SH1106_I2C_ADDR) ? 0x3D : SH1106_I2C_ADDR;
        if (i2c_master_probe(h->bus, alt, 50) == ESP_OK) {
            ESP_LOGW(TAG, "地址 0x%02X 无响应，但 0x%02X 有响应，已自动切换", addr, alt);
            addr = alt;
        } else {
            ESP_LOGE(TAG, "OLED 无响应（0x%02X 和 0x%02X 都找不到）", addr, alt);
            ESP_LOGE(TAG, "请按顺序检查：");
            ESP_LOGE(TAG, "  1) 接线：SDA=%d，SCL=%d（两根是否接反/接松）", sda_io, scl_io);
            ESP_LOGE(TAG, "  2) 共地：OLED 的 GND 必须和 ESP32-S3 的 GND 连在一起");
            ESP_LOGE(TAG, "  3) 供电：OLED 的 VCC 建议接 3.3V（不要接 5V）");
            ESP_LOGE(TAG, "  4) 地址：若背面 SA0/D/C 接高，地址是 0x3D");
            return ESP_ERR_NOT_FOUND;
        }
    }

    /* ---- 在总线上挂载 SH1106 设备 ---- */
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,                 /* 100 kHz，先求稳，通了再调回 400k */
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(h->bus, &dev_cfg, &h->dev), TAG, "add SH1106 设备失败");

    /* ---- SH1106 初始化序列（参考 u8g2 sh1106_128x64_noname）---- */
    ESP_RETURN_ON_ERROR(sh1106_cmd(h, 0xAE), TAG, "init cmd 0xAE");         /* 关闭显示 */
    ESP_RETURN_ON_ERROR(sh1106_cmd2(h, 0xD5, 0x80), TAG, "init 0xD5");      /* 时钟分频 / 振荡频率 */
    ESP_RETURN_ON_ERROR(sh1106_cmd2(h, 0xA8, 0x3F), TAG, "init 0xA8");      /* 多路复用比例 1/64 */
    ESP_RETURN_ON_ERROR(sh1106_cmd2(h, 0xD3, 0x00), TAG, "init 0xD3");      /* 显示偏移 0 */
    ESP_RETURN_ON_ERROR(sh1106_cmd(h, 0x40), TAG, "init 0x40");             /* 起始行 = 0 */
    ESP_RETURN_ON_ERROR(sh1106_cmd2(h, 0xAD, 0x8B), TAG, "init 0xAD");      /* 打开内部 DC-DC 电荷泵 */
    ESP_RETURN_ON_ERROR(sh1106_cmd(h, 0x33), TAG, "init 0x33");             /* 电荷泵电压 (0x30~0x33) */
    ESP_RETURN_ON_ERROR(sh1106_cmd(h, 0xA1), TAG, "init 0xA1");             /* 段重映射 */
    ESP_RETURN_ON_ERROR(sh1106_cmd(h, 0xC8), TAG, "init 0xC8");             /* COM 扫描方向反向 */
    ESP_RETURN_ON_ERROR(sh1106_cmd2(h, 0xDA, 0x12), TAG, "init 0xDA");      /* COM 引脚硬件配置 */
    ESP_RETURN_ON_ERROR(sh1106_cmd2(h, 0x81, 0x80), TAG, "init 0x81");      /* 对比度 */
    ESP_RETURN_ON_ERROR(sh1106_cmd2(h, 0xD9, 0x1F), TAG, "init 0xD9");      /* 预充电周期 */
    ESP_RETURN_ON_ERROR(sh1106_cmd2(h, 0xDB, 0x40), TAG, "init 0xDB");      /* VCOMH 去选电平 */
    ESP_RETURN_ON_ERROR(sh1106_cmd(h, 0xA6), TAG, "init 0xA6");             /* 正常显示（非反色） */
    ESP_RETURN_ON_ERROR(sh1106_cmd(h, 0xA4), TAG, "init 0xA4");             /* 输出跟随 RAM */
    ESP_RETURN_ON_ERROR(sh1106_cmd(h, 0xAF), TAG, "init 0xAF");             /* 打开显示 */

    ESP_LOGI(TAG, "SH1106 初始化完成, addr=0x%02X, SDA=%d, SCL=%d", addr, sda_io, scl_io);
    return ESP_OK;
}

esp_err_t sh1106_update(sh1106_handle_t *h, const uint8_t *fb)
{
    if (h == NULL || fb == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t lo_col = 0x00 | (SH1106_COL_OFFSET & 0x0F);   /* 低 4 位列地址 */
    uint8_t hi_col = 0x10 | ((SH1106_COL_OFFSET >> 4) & 0x07); /* 高 3 位列地址 */

    for (int page = 0; page < SH1106_PAGES; page++) {
        /* 选择页 */
        esp_err_t err = sh1106_cmd(h, 0xB0 | page);
        if (err != ESP_OK) return err;

        /* 设置列起始地址 */
        err = sh1106_cmd(h, lo_col);
        if (err != ESP_OK) return err;
        err = sh1106_cmd(h, hi_col);
        if (err != ESP_OK) return err;

        /* 控制字节 0x40 表示后面是显示数据，一次写满一行 128 字节 */
        uint8_t buf[1 + SH1106_WIDTH];
        buf[0] = 0x40;
        memcpy(&buf[1], &fb[page * SH1106_WIDTH], SH1106_WIDTH);
        err = i2c_master_transmit(h->dev, buf, sizeof(buf), 100);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}

esp_err_t sh1106_set_contrast(sh1106_handle_t *h, uint8_t contrast)
{
    return sh1106_cmd2(h, 0x81, contrast);
}

esp_err_t sh1106_set_display(sh1106_handle_t *h, bool on)
{
    return sh1106_cmd(h, on ? 0xAF : 0xAE);
}
