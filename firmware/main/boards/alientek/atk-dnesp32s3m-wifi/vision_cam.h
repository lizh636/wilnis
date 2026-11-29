#ifndef _VISION_CAM_H_
#define _VISION_CAM_H_

/* 引脚、地址、追踪参数都在 config.h 里 */
#include "config.h"

#include <driver/i2c_master.h>

#include <cstdint>
#include <string>

/*
 * 外接 Hiwonder AI 视觉模块驱动（4 芯 I2C：5V/GND/SDA/SCL）。
 *
 * 幻尔有两代完全不同的模块，两者地址、寄存器宽度、坐标系都不一样，
 * 所以这里做**自动识别**，两种协议都支持：
 *
 * ┌─────────────────┬──────────────────────┬───────────────────────────┐
 * │                 │ ESP32S3-Cam (0x52)   │ WonderCam 小幻熊 (0x32)   │
 * ├─────────────────┼──────────────────────┼───────────────────────────┤
 * │ 寄存器地址       │ 8 位（发 1 字节）     │ 16 位小端（发 lo, hi）    │
 * │ 识别在哪做的     │ 模块自己（需烧对应固件）│ 模块自己（K210，自带屏幕）│
 * │ 坐标范围         │ 240 x 240            │ 320 x 240                 │
 * │ 人脸结果         │ 寄存器 0x01，4 字节   │ 0x0400 摘要 + 0x0430 明细 │
 * │ 坐标含义         │ 中心点（uint8）       │ 中心点（int16）+ w/h      │
 * └─────────────────┴──────────────────────┴───────────────────────────┘
 *
 * ★★ ESP32S3-Cam 必须先在模块上烧"人脸识别固件" ★★
 *   模块出厂预装的是**图传固件**（连 HW_ESP32Cam 热点看画面），此时 I2C 不会有
 *   人脸数据。要用人脸追踪，必须先给模块烧幻尔官方的人脸识别程序
 *   （FaceDetection.ino / FaceDetection.bin），详见板目录下的 README。
 *
 * 两个协议的坐标都是"检测框中心点"（官方从机固件里就是 center_x/center_y 这么
 * 算的），不是左上角 —— miniArm 文档正文写 upper-left corner 是笔误。
 */
class VisionCam {
public:
    /* 模块内置的识别功能。ESP32S3-Cam 靠"烧哪个固件"决定，不支持在线切换；
     * WonderCam 支持通过 I2C 切换。 */
    enum class Func : uint8_t {
        kFaceDetect = 1,  /* 人脸识别（追踪用的就是这个） */
        kColorDetect = 5, /* 颜色识别（仅 WonderCam） */
    };

    /* 识别到的模块型号 / 协议。 */
    enum class Protocol {
        kNone = 0,    /* 没找到任何模块 */
        kEsp32S3Cam,  /* Hiwonder ESP32S3-Cam（miniArm 套件，0x52） */
        kWonderCam,   /* Hiwonder WonderCam 小幻熊（0x32） */
    };

    /* 模块返回的一个目标框（坐标是"检测框中心"，原点在画面左上角）。 */
    struct Box {
        int cx = 0; /* 中心 X */
        int cy = 0; /* 中心 Y */
        int w = 0;  /* 框宽 */
        int h = 0;  /* 框高 */
        int id = 0; /* 人脸 ID：WonderCam 里学过的人脸才有意义；0xFF=未学习 */

        int area() const { return w * h; }
    };

    /* 一次最多缓存多少个人脸（ESP32S3-Cam 固件只报 1 个，WonderCam 最多 30 个）。 */
    static constexpr int kMaxTargets = 8;
    static constexpr int kMaxSlots = 30;

    VisionCam(i2c_master_bus_handle_t bus, uint8_t forced_addr = 0);
    ~VisionCam();

    VisionCam(const VisionCam&) = delete;
    VisionCam& operator=(const VisionCam&) = delete;

    /* 挂载设备 + 自动识别模块 + （WonderCam）切到人脸识别。
     * 返回 false 表示没找到模块；其它外设不受影响。 */
    bool Init();

    bool online() const { return online_; }
    Protocol protocol() const { return protocol_; }
    uint8_t address() const { return addr_; }
    const char* protocol_name() const;

    /* 模块识别坐标系（由协议决定）：中心点与尺寸。 */
    int frame_width() const { return frame_width_; }
    int frame_height() const { return frame_height_; }
    int center_x() const { return frame_width_ / 2; }
    int center_y() const { return frame_height_ / 2; }

    /* 切换识别功能（仅 WonderCam 有效；ESP32S3-Cam 返回 false）。 */
    bool SetFunction(Func fn);

    /* 读一次识别结果；返回 false 表示这次读失败（模块离线/总线错误）。
     * 注意：返回 true 不代表"看到人"，看到人要看 target_count()。 */
    bool Poll();

    int target_count() const { return target_count_; }
    bool GetTarget(int index, Box* out) const;
    /* 取面积最大的目标（离镜头最近的），追踪用它更稳。 */
    bool GetPrimaryTarget(Box* out) const;

    /* 诊断用：把模块 reg 开始的 len 个字节原始值打进日志。 */
    void DumpRegisters(uint8_t reg, uint8_t len);

    /*
     * 摄像头自检：把"到底通没通、有没有数据"讲清楚，并返回一句可以直接
     * 播报/回答用户的中文结论。attempts = 连续读几次（每次间隔 120ms）。
     *
     * 这是排查"摄像头能不能用"的主要手段，判据分三种：
     *   ① 找不到模块（无 ACK）→ 接线/供电问题，或者模块里还是**出厂图传固件**
     *      （图传固件根本不注册 I2C 从机，所以查不到地址）；
     *   ② 有 ACK 但连读几次都是全 0 → 识别固件在跑，只是画面里没看到人脸
     *      （或烧的是颜色识别固件）；
     *   ③ 有 ACK 且宽/高 > 0 → 完全正常。
     */
    std::string SelfTest(int attempts = 3);

private:
    /* ---- 底层 I2C（协议相关的头部长度差异都在这里吃掉）---- */
    bool WriteRegs(uint8_t reg, const uint8_t* data, size_t len);
    bool ReadRegs(uint8_t reg, uint8_t* data, size_t len);
    /* 16 位小端寄存器地址（WonderCam）。 */
    bool WriteRegs16(uint16_t reg, const uint8_t* data, size_t len);
    bool ReadRegs16(uint16_t reg, uint8_t* data, size_t len);

    bool AddDevice(uint8_t addr);
    void ScanBus();
    bool DetectProtocol(uint8_t forced_addr);

    /* I2C 事务成功时的统一收尾：清失败计数，并把"离线"标记拉回在线。
     * 必须有这个 —— 否则一次瞬时抖动把 online_ 打成 false 后，
     * Poll() 会一直早退、再也不读总线，模块就"永久离线"了。 */
    void NoteIoSuccess();

    /* ---- 两套协议的取结果实现 ---- */
    void PollEsp32S3Cam();
    void PollWonderCam();

    i2c_master_bus_handle_t bus_ = nullptr;
    i2c_master_dev_handle_t dev_ = nullptr;
    uint8_t addr_ = 0;
    uint8_t forced_addr_ = 0; /* config 里强制指定的地址；0 = 自动识别 */
    Protocol protocol_ = Protocol::kNone;
    bool dev_added_ = false;
    bool online_ = false;

    int frame_width_ = 0;
    int frame_height_ = 0;

    int target_count_ = 0;
    Box targets_[kMaxTargets] = {};
    uint32_t fail_count_ = 0;       /* 连续失败次数，用来给日志限频 / 判定离线 */
    uint32_t mode_mismatch_count_ = 0; /* 模块当前功能不是人脸识别的次数 */
    uint32_t last_offline_probe_ms_ = 0; /* 上一次"离线重试探测"的时间戳 */
};

#endif  // _VISION_CAM_H_
