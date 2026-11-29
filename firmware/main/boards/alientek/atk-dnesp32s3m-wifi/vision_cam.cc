#include "vision_cam.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdio>
#include <cstring>

#define TAG "vision_cam"

/*
 * 本文件里所有寄存器地址、字节布局都来自幻尔官方源码，不是猜的：
 *
 *  ESP32S3-Cam (0x52) —— miniArm 套件
 *    从机固件 FaceDetection/iic_data_send.cpp：地址 0x52，收到 1 字节寄存器号，
 *    若为 0x01 则回 4 字节 {center_x, center_y, w, h}；
 *    FaceDetection.ino 里 register_camera(... FRAMESIZE_240X240 ...) ⇒ 坐标 240x240；
 *    face_detection.cpp 里 center_x = box[0] + (box[2]-box[0])/2 ⇒ **中心点**。
 *    主机库 hw_esp32cam_ctl.cpp：先写 1 字节 reg，再 requestFrom(0x52, len)。
 *
 *  WonderCam (0x32) —— 小幻熊 / MaxArm 套件
 *    WonderCam.cpp：写/读都是先发 2 字节寄存器地址（小端 lo, hi）；
 *    功能号寄存器 0x0035；updateResult() 按功能读结果块，人脸 = 0x0400 起 48 字节；
 *    getFaceOfId/getFaceOfIndex：明细在 0x0430 + slot*16，16 字节
 *    {int16 x, int16 y, uint16 w, uint16 h}，x/y 同样是中心点（官方例程直接拿
 *    p.x 和 160、p.y 和 120 做 PID 目标值）。
 */

namespace {

/* 两个模块的默认 I2C 地址（来自各自官方源码里的宏；可在 config.h 里改）。 */
constexpr uint8_t kEsp32CamAddr = VISION_I2C_ADDR_ESP32CAM;   /* 0x52 */
constexpr uint8_t kWonderCamAddr = VISION_I2C_ADDR_WONDERCAM; /* 0x32 */

/* ---- ESP32S3-Cam ---- */
constexpr uint8_t kCam52RegFace = 0x01; /* 回 4 字节：中心 X、中心 Y、宽、高 */
constexpr int kCam52FrameWidth = 240;   /* FRAMESIZE_240X240 */
constexpr int kCam52FrameHeight = 240;

/* ---- WonderCam（16 位寄存器地址，小端）---- */
constexpr uint16_t kWonderRegFirmware = 0x0000; /* 16 字节固件版本串 */
constexpr uint16_t kWonderRegFunc = 0x0035;     /* 当前功能号 */
constexpr uint16_t kWonderRegFaceSumm = 0x0400; /* 人脸摘要 48 字节 */
constexpr uint16_t kWonderRegFaceBox = 0x0430;  /* 人脸明细，每个 slot 16 字节 */
constexpr int kWonderSummLen = 48;
constexpr int kWonderSlotStride = 16;
constexpr int kWonderSlotIdOffset = 4; /* 摘要里第 4 字节起是各 slot 的人脸 ID */
constexpr int kWonderSlotCount = 30;
constexpr int kWonderFrameWidth = 320;
constexpr int kWonderFrameHeight = 240;

/*
 * 超时给得比较宽（300ms），原因：
 *  - 默认配置下视觉模块独占一条 I2C，正常读一帧只要 1ms 左右，300ms 纯粹是余量；
 *  - 但如果有人在 config.h 里把 VISION_I2C_SHARE_OLED_BUS 改成 1，这条总线上就还挂着
 *    SH1106 表情屏 —— 它每 33ms 整帧重刷 1024 字节，100kHz 下一次刷新 ≈93ms，总线基本
 *    一直是满的。视觉模块的读必须能"排队等完一整帧 OLED 刷新"，否则会大量超时、
 *    看起来像模块掉线。
 */
constexpr int kI2cTimeoutMs = 300;
constexpr uint32_t kFailLogEvery = 20; /* 每 N 次失败打一条日志，避免刷屏 */

/* 模块连续失败多少次算"离线"，避免偶发一次总线抖动就报离线。 */
constexpr uint32_t kOfflineAfterFailures = 5;

uint16_t RdU16Le(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
int16_t RdS16Le(const uint8_t* p) { return static_cast<int16_t>(RdU16Le(p)); }

void NoteIoFailure(const char* what, esp_err_t err, uint32_t* fail_count, bool* online) {
    const uint32_t n = ++(*fail_count);
    if (n == 1 || (n % kFailLogEvery) == 0) {
        ESP_LOGW(TAG, "%s 失败（连续 %u 次）：%s", what, static_cast<unsigned>(n),
                 esp_err_to_name(err));
    }
    if (n >= kOfflineAfterFailures) {
        *online = false;
    }
}

}  // namespace

VisionCam::VisionCam(i2c_master_bus_handle_t bus, uint8_t forced_addr)
    : bus_(bus), forced_addr_(forced_addr) {}

VisionCam::~VisionCam() {
    if (dev_added_ && bus_ != nullptr && dev_ != nullptr) {
        i2c_master_bus_rm_device(dev_);
        dev_ = nullptr;
        dev_added_ = false;
    }
}

const char* VisionCam::protocol_name() const {
    switch (protocol_) {
        case Protocol::kEsp32S3Cam:
            return "Hiwonder ESP32S3-Cam (0x52, 8 位寄存器)";
        case Protocol::kWonderCam:
            return "Hiwonder WonderCam (0x32, 16 位寄存器)";
        default:
            return "未知";
    }
}

/* ============================ 初始化与识别 ============================ */

bool VisionCam::Init() {
    if (bus_ == nullptr) {
        ESP_LOGE(TAG, "I2C 总线为空，视觉模块不可用");
        return false;
    }

    /* 候选地址：config 强制指定时只试它，否则先 0x52（ESP32S3-Cam）再 0x32（WonderCam）。 */
    uint8_t candidates[2] = {kEsp32CamAddr, kWonderCamAddr};
    int candidate_count = 2;
    if (forced_addr_ != 0) {
        candidates[0] = forced_addr_;
        candidate_count = 1;
    }

    for (int i = 0; i < candidate_count; ++i) {
        const uint8_t addr = candidates[i];
        if (i2c_master_probe(bus_, addr, 50) != ESP_OK) {
            continue;
        }
        if (!AddDevice(addr)) {
            continue;
        }

        if (addr == kEsp32CamAddr) {
            protocol_ = Protocol::kEsp32S3Cam;
            frame_width_ = kCam52FrameWidth;
            frame_height_ = kCam52FrameHeight;
        } else {
            protocol_ = Protocol::kWonderCam;
            frame_width_ = kWonderFrameWidth;
            frame_height_ = kWonderFrameHeight;

            char ver[17] = {0};
            if (ReadRegs16(kWonderRegFirmware, reinterpret_cast<uint8_t*>(ver), 16)) {
                ver[16] = '\0';
                ESP_LOGI(TAG, "WonderCam 版本串：%s", ver);
            } else {
                ESP_LOGW(TAG, "地址 0x%02X 有应答，但读不到版本串；如果不是 WonderCam，"
                              "请在 config.h 里用 VISION_I2C_FORCE_ADDR 指定模块地址",
                         static_cast<unsigned>(addr));
            }
        }
        online_ = true;
        fail_count_ = 0;
        break;
    }

    if (protocol_ == Protocol::kNone) {
        ESP_LOGW(TAG, "没有找到视觉模块（试过地址 0x%02X / 0x%02X）",
                 static_cast<unsigned>(kEsp32CamAddr), static_cast<unsigned>(kWonderCamAddr));
        ScanBus();
        return false;
    }

    ESP_LOGI(TAG, "视觉模块已就绪：%s，I2C 地址 0x%02X，识别坐标系 %dx%d（画面中心 %d,%d）",
             protocol_name(), static_cast<unsigned>(addr_), frame_width_, frame_height_,
             center_x(), center_y());

    if (protocol_ == Protocol::kWonderCam) {
        /* WonderCam 上电默认可能停在颜色识别，必须切到人脸识别，
         * 否则 updateResult 读回来的是别的结果块（官方例程也是 setup 里就切）。 */
        if (!SetFunction(Func::kFaceDetect)) {
            ESP_LOGW(TAG, "切到人脸识别失败：请确认模块当前没有被别的程序占用");
        }
    } else {
        ESP_LOGI(TAG, "ESP32S3-Cam：请确认模块里烧的是**人脸识别固件**，"
                      "出厂预装的图传固件在 I2C 上不会有人脸数据");
    }

    return true;
}

bool VisionCam::AddDevice(uint8_t addr) {
    if (dev_added_ && dev_ != nullptr) {
        i2c_master_bus_rm_device(dev_);
        dev_ = nullptr;
        dev_added_ = false;
    }

    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = addr;
    cfg.scl_speed_hz = VISION_I2C_FREQ_HZ;

    const esp_err_t err = i2c_master_bus_add_device(bus_, &cfg, &dev_);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "在 I2C 总线上挂载视觉模块失败(0x%02X)：%s", static_cast<unsigned>(addr),
                 esp_err_to_name(err));
        dev_ = nullptr;
        return false;
    }
    addr_ = addr;
    dev_added_ = true;
    return true;
}

void VisionCam::ScanBus() {
    ESP_LOGI(TAG, "扫描 I2C 总线（0x08 ~ 0x77），确认模块到底挂在哪个地址：");
    int found = 0;
    for (uint16_t addr = 0x08; addr <= 0x77; ++addr) {
        if (i2c_master_probe(bus_, addr, 20) == ESP_OK) {
            const char* hint = "";
            if (addr == kWonderCamAddr) {
                hint = "  ← 可能是 WonderCam";
            } else if (addr == kEsp32CamAddr) {
                hint = "  ← 可能是 ESP32S3-Cam";
            } else if (addr == 0x3C || addr == 0x3D) {
                hint = "  ← OLED";
            }
            ESP_LOGI(TAG, "  发现设备 0x%02X%s", static_cast<unsigned>(addr), hint);
            ++found;
        }
    }
    if (found == 0) {
        ESP_LOGW(TAG, "总线上一个设备都没有：先检查 5V / GND / SDA / SCL 四根线是否插好、是否共地");
    } else {
        ESP_LOGI(TAG, "扫描完成，共 %d 个设备", found);
    }
}

bool VisionCam::SetFunction(Func fn) {
    if (protocol_ != Protocol::kWonderCam) {
        /* ESP32S3-Cam 的功能由模块里烧的固件决定，不能在线切换。 */
        ESP_LOGW(TAG, "当前模块不支持在线切换识别功能（请给模块烧对应功能的固件）");
        return false;
    }

    const uint8_t value = static_cast<uint8_t>(fn);
    if (!WriteRegs16(kWonderRegFunc, &value, 1)) {
        return false;
    }

    /* 官方库是写完之后 50ms 轮询一次，最多 80 次。这里放宽到 20 × 20ms，
     * 超时就认为没切过去（模块忙 / 菜单被手动占用）。 */
    for (int i = 0; i < 20; ++i) {
        vTaskDelay(pdMS_TO_TICKS(20));
        uint8_t current = 0;
        if (ReadRegs16(kWonderRegFunc, &current, 1) && current == value) {
            ESP_LOGI(TAG, "识别功能已切换到 %u（人脸识别）", static_cast<unsigned>(value));
            return true;
        }
    }
    return false;
}

/* ============================ 读取识别结果 ============================ */

bool VisionCam::Poll() {
    target_count_ = 0;
    if (dev_ == nullptr || protocol_ == Protocol::kNone) {
        return false;
    }

    if (!online_) {
        /* 离线了也不能永远放弃：每 2 秒重试一次。可能是刚才总线抖了一下，
         * 也可能是用户刚把线插好 / 刚给模块刷完固件。
         * 只要有一次读成功，底层的 NoteIoSuccess() 就会把 online_ 拉回来。 */
        const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
        if (now - last_offline_probe_ms_ < 2000) {
            return false;
        }
        last_offline_probe_ms_ = now;
        ESP_LOGI(TAG, "视觉模块当前标记为离线，重试探测…");
    }

    switch (protocol_) {
        case Protocol::kEsp32S3Cam:
            PollEsp32S3Cam();
            break;
        case Protocol::kWonderCam:
            PollWonderCam();
            break;
        default:
            return false;
    }
    return online_;
}

void VisionCam::PollEsp32S3Cam() {
    /* 从机在收到寄存器号 0x01 时回 4 字节：中心 X、中心 Y、宽、高（都是 uint8）。
     * 宽 == 0 就表示这一帧没检测到人脸。 */
    uint8_t data[4] = {0};
    if (!ReadRegs(kCam52RegFace, data, sizeof(data))) {
        return;
    }
    if (data[2] == 0 || data[3] == 0) {
        return; /* 没有人脸 */
    }

    Box box;
    box.cx = data[0];
    box.cy = data[1];
    box.w = data[2];
    box.h = data[3];
    box.id = 0;
    targets_[0] = box;
    target_count_ = 1;
}

void VisionCam::PollWonderCam() {
    /* 先看模块当前是不是在处理"人脸识别"。 */
    uint8_t current_func = 0;
    if (!ReadRegs16(kWonderRegFunc, &current_func, 1)) {
        return;
    }
    if (current_func != static_cast<uint8_t>(Func::kFaceDetect)) {
        if ((++mode_mismatch_count_ % 100) == 1) {
            ESP_LOGW(TAG, "模块当前功能号是 %u，不是人脸识别(%u)；追踪拿不到人脸数据",
                     static_cast<unsigned>(current_func),
                     static_cast<unsigned>(Func::kFaceDetect));
        }
        return;
    }
    mode_mismatch_count_ = 0;

    /* 摘要块：summ[1] = 检测到的人脸总数，summ[4 + n] = 第 n 个 slot 的人脸 ID
     * （0xFF 表示未学习的人脸）。 */
    uint8_t summ[kWonderSummLen] = {0};
    if (!ReadRegs16(kWonderRegFaceSumm, summ, sizeof(summ))) {
        return;
    }

    const int total = summ[1];
    int count = 0;
    for (int slot = 0; slot < total && slot < kWonderSlotCount && count < kMaxTargets; ++slot) {
        uint8_t raw[kWonderSlotStride] = {0};
        if (!ReadRegs16(kWonderRegFaceBox + slot * kWonderSlotStride, raw, sizeof(raw))) {
            return;
        }

        Box box;
        box.cx = RdS16Le(raw + 0); /* 中心 X（官方固件里就是中心点） */
        box.cy = RdS16Le(raw + 2); /* 中心 Y */
        box.w = RdU16Le(raw + 4);
        box.h = RdU16Le(raw + 6);
        box.id = summ[kWonderSlotIdOffset + slot];
        if (box.w <= 0 || box.h <= 0) {
            continue;
        }
        targets_[count++] = box;
    }
    target_count_ = count;
}

bool VisionCam::GetTarget(int index, Box* out) const {
    if (out == nullptr || index < 0 || index >= target_count_) {
        return false;
    }
    *out = targets_[index];
    return true;
}

bool VisionCam::GetPrimaryTarget(Box* out) const {
    if (out == nullptr || target_count_ <= 0) {
        return false;
    }
    int best = 0;
    for (int i = 1; i < target_count_; ++i) {
        if (targets_[i].area() > targets_[best].area()) {
            best = i;
        }
    }
    *out = targets_[best];
    return true;
}

/* ============================ 底层 I2C ============================ */

void VisionCam::NoteIoSuccess() {
    fail_count_ = 0;
    if (!online_) {
        online_ = true;
        ESP_LOGI(TAG, "视觉模块恢复在线（I2C 应答正常）");
    }
}

bool VisionCam::WriteRegs(uint8_t reg, const uint8_t* data, size_t len) {
    if (dev_ == nullptr || len + 1 > 16) {
        return false;
    }
    uint8_t buf[16];
    buf[0] = reg;
    if (len > 0 && data != nullptr) {
        std::memcpy(buf + 1, data, len);
    }
    const esp_err_t err = i2c_master_transmit(dev_, buf, len + 1, kI2cTimeoutMs);
    if (err != ESP_OK) {
        NoteIoFailure("写寄存器", err, &fail_count_, &online_);
        return false;
    }
    NoteIoSuccess();
    return true;
}

bool VisionCam::ReadRegs(uint8_t reg, uint8_t* data, size_t len) {
    if (dev_ == nullptr || data == nullptr) {
        return false;
    }
    /* 分两次事务：先"写寄存器号"并 STOP，再单独读。
     * 官方主机库就是这么做的（beginTransmission/write/endTransmission 之后
     * 再 requestFrom）。模块侧是 Arduino 从机，onReceive 需要一次完整的
     * STOP 才会被触发，用重复起始位的复合读在部分版本上会拿不到数据。 */
    esp_err_t err = i2c_master_transmit(dev_, &reg, 1, kI2cTimeoutMs);
    if (err == ESP_OK) {
        err = i2c_master_receive(dev_, data, len, kI2cTimeoutMs);
    }
    if (err != ESP_OK) {
        NoteIoFailure("读寄存器", err, &fail_count_, &online_);
        return false;
    }
    NoteIoSuccess();
    return true;
}

bool VisionCam::WriteRegs16(uint16_t reg, const uint8_t* data, size_t len) {
    if (dev_ == nullptr || len + 2 > 16) {
        return false;
    }
    uint8_t buf[16];
    buf[0] = static_cast<uint8_t>(reg & 0xFF);        /* 小端：先低字节 */
    buf[1] = static_cast<uint8_t>((reg >> 8) & 0xFF); /* 再高字节 */
    if (len > 0 && data != nullptr) {
        std::memcpy(buf + 2, data, len);
    }
    const esp_err_t err = i2c_master_transmit(dev_, buf, len + 2, kI2cTimeoutMs);
    if (err != ESP_OK) {
        NoteIoFailure("写寄存器(16 位地址)", err, &fail_count_, &online_);
        return false;
    }
    NoteIoSuccess();
    return true;
}

bool VisionCam::ReadRegs16(uint16_t reg, uint8_t* data, size_t len) {
    if (dev_ == nullptr || data == nullptr) {
        return false;
    }
    uint8_t header[2] = {static_cast<uint8_t>(reg & 0xFF),
                         static_cast<uint8_t>((reg >> 8) & 0xFF)};
    /* 和官方 WonderCam 库一致：先发 2 字节寄存器地址并 STOP，再单独读。 */
    esp_err_t err = i2c_master_transmit(dev_, header, sizeof(header), kI2cTimeoutMs);
    if (err == ESP_OK) {
        err = i2c_master_receive(dev_, data, len, kI2cTimeoutMs);
    }
    if (err != ESP_OK) {
        NoteIoFailure("读寄存器(16 位地址)", err, &fail_count_, &online_);
        return false;
    }
    NoteIoSuccess();
    return true;
}

void VisionCam::DumpRegisters(uint8_t reg, uint8_t len) {
    if (protocol_ == Protocol::kNone || dev_ == nullptr) {
        return;
    }
    uint8_t buf[32] = {0};
    if (len > sizeof(buf)) {
        len = sizeof(buf);
    }

    const bool ok = (protocol_ == Protocol::kWonderCam) ? ReadRegs16(reg, buf, len)
                                                        : ReadRegs(reg, buf, len);
    if (!ok) {
        ESP_LOGW(TAG, "dump 寄存器 0x%02X 失败", reg);
        return;
    }

    char line[3 * 32 + 1] = {0};
    for (int i = 0; i < len; ++i) {
        std::snprintf(line + i * 3, 4, "%02X ", buf[i]);
    }
    ESP_LOGI(TAG, "寄存器 0x%02X[%d] = %s", reg, len, line);
}

/* ============================ 自检 ============================ */

std::string VisionCam::SelfTest(int attempts) {
    if (attempts < 1) {
        attempts = 1;
    }

    /* 开机时没找到的话，这里再探一次 —— 用户可能刚把线插好。 */
    if (protocol_ == Protocol::kNone) {
        Init();
    }

    if (protocol_ == Protocol::kNone || dev_ == nullptr) {
        ESP_LOGW(TAG, "自检：I2C 上找不到视觉模块");
        ESP_LOGW(TAG, "自检不通过的三种常见原因（按可能性排序）：");
        ESP_LOGW(TAG, "  1) 模块里还是出厂的**图传固件**：官方说明「每个功能都要给模块烧对应程序」，");
        ESP_LOGW(TAG, "     图传固件很可能不提供 I2C 从机，那样地址探测必然失败；");
        ESP_LOGW(TAG, "  2) 接线：5V / GND / SDA / SCL 是否插好、是否与主板共地；");
        ESP_LOGW(TAG, "  3) 上拉电阻：SDA、SCL 各自要有 4.7kΩ 上拉到 3.3V。");
        ESP_LOGW(TAG, "     ESP32 内部上拉只有 ~45kΩ，对 I2C 太弱，飞线时经常因此收不到 ACK。");
        return std::string(
            "摄像头自检不通过：主板 I2C 上找不到模块（0x52 和 0x32 都没有应答）。"
            "请按顺序检查：第一，模块里是不是还烧着出厂的图传固件——"
            "要用人脸识别必须先给模块烧人脸识别固件；"
            "第二，5V、GND、SDA、SCL 四根线有没有接好、有没有共地；"
            "第三，SDA 和 SCL 上有没有 4.7k 电阻上拉到 3.3V。");
    }

    ESP_LOGI(TAG, "===== 视觉模块自检 =====");
    ESP_LOGI(TAG, "I2C 地址 0x%02X 应答正常；%s", static_cast<unsigned>(addr_), protocol_name());

    if (protocol_ == Protocol::kWonderCam) {
        char ver[17] = {0};
        uint8_t func = 0;
        uint8_t summ[kWonderSummLen] = {0};
        const bool ok_ver = ReadRegs16(kWonderRegFirmware, reinterpret_cast<uint8_t*>(ver), 16);
        ver[16] = '\0';
        const bool ok_func = ReadRegs16(kWonderRegFunc, &func, 1);
        const bool ok_summ = ReadRegs16(kWonderRegFaceSumm, summ, sizeof(summ));

        ESP_LOGI(TAG, "版本串='%s'(%s) 当前功能=%u(%s) 人脸数=%u(%s)", ver, ok_ver ? "读到" : "读失败",
                 static_cast<unsigned>(func), ok_func ? "读到" : "读失败",
                 static_cast<unsigned>(summ[1]), ok_summ ? "读到" : "读失败");

        if (!ok_func || !ok_summ) {
            return std::string(
                "摄像头自检：模块能应答，但读寄存器失败（多半是接线接触不良），详见串口日志。");
        }
        if (func != static_cast<uint8_t>(Func::kFaceDetect)) {
            /* 顺手切回人脸识别，省得用户再进模块菜单点。 */
            SetFunction(Func::kFaceDetect);
            return std::string(
                "摄像头自检：WonderCam 在线，但当前不在人脸识别模式；我已经帮你切回来了，请再试一次。");
        }
        if (summ[1] > 0) {
            return "摄像头自检通过：WonderCam 在线，画面里检测到 " + std::to_string(summ[1]) +
                   " 个人脸。";
        }
        return std::string(
            "摄像头自检：WonderCam 在线且在人脸识别模式，但当前画面里没有人脸（把脸正对镜头再试）。");
    }

    /* ESP32S3-Cam：寄存器 0x01 回 4 字节 = 中心X、中心Y、宽、高。 */
    for (int i = 0; i < attempts; ++i) {
        uint8_t d[4] = {0};
        if (ReadRegs(kCam52RegFace, d, sizeof(d))) {
            ESP_LOGI(TAG, "第 %d/%d 次读寄存器 0x01：%02X %02X %02X %02X（中心 %d,%d；框 %d x %d）",
                     i + 1, attempts, d[0], d[1], d[2], d[3], d[0], d[1], d[2], d[3]);
            if (d[2] > 0 && d[3] > 0) {
                return "摄像头自检通过：模块在线，画面里能看到人脸（框 " + std::to_string(d[2]) +
                       "x" + std::to_string(d[3]) + "，中心 " + std::to_string(d[0]) + "," +
                       std::to_string(d[1]) + "）。";
            }
        } else {
            ESP_LOGW(TAG, "第 %d/%d 次读寄存器 0x01 失败", i + 1, attempts);
        }
        if (i + 1 < attempts) {
            vTaskDelay(pdMS_TO_TICKS(120));
        }
    }

    return std::string(
        "摄像头自检：模块在线（I2C 应答正常），但连读几次人脸数据都是全 0（没有人脸）。"
        "说明识别固件在跑，只是画面里没看到人脸——把脸正对镜头、光线亮一点再试。"
        "如果人脸就在正前方还是全 0，那多半是模块里烧的是颜色识别固件，需要重烧人脸识别固件。");
}
