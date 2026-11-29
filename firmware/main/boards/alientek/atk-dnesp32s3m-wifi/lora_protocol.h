#pragma once

/*
 * 两块单片机之间走 LoRa 的**帧协议**（AI 板 <-> 远端节点）。
 *
 * 为什么必须有它：ATK-LORA-01 在透传模式下只是一个"字节管道" ——
 *   · 没有包边界（一次发送可能被拆成两段，两次发送可能粘在一起）
 *   · 没有地址（谁发的、发给谁，模块不管）
 *   · 没有校验（433MHz 上偶发误码是常态）
 * 所以上层必须自己定帧。这个头文件是**两块板子共用**的：AI 板和远端节点的
 * 固件各包含一份（内容完全一致即可互通）。
 *
 * 帧格式（小端）：
 *   偏移  字段      说明
 *   0-1   0xAA 0x55 同步头
 *   2     ver=1     协议版本
 *   3     dst       目标节点 ID（0xFF = 广播）
 *   4     src       发送方节点 ID
 *   5     type      消息类型（见 LoraMsgType）
 *   6     seq       序号（请求/应答配对；0 表示不需要应答）
 *   7     len       负载长度 0..LORA_MAX_PAYLOAD
 *   8..   payload   负载（通常是 UTF-8 文本，便于串口里直接看懂）
 *   末 2  crc16     CRC16-CCITT(MODBUS)，覆盖 ver..payload，小端
 *
 * 负载用文本的好处：抓串口日志时能直接读懂（"temp=26.4,hum=55"），
 * 同时又保留了二进制帧的同步/长度/校验能力。
 */
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>

#define LORA_SYNC0 0xAA
#define LORA_SYNC1 0x55
#define LORA_PROTO_VER 1
#define LORA_MAX_PAYLOAD 200
#define LORA_BROADCAST 0xFF

enum LoraMsgType : uint8_t {
    kLoraPing = 0x01,      /* 心跳请求：对面回 Pong */
    kLoraPong = 0x02,      /* 心跳应答：负载可放版本/运行时间 */
    kLoraReport = 0x10,    /* 数据上报：负载 = "temp=26.4,hum=55" */
    kLoraAlert = 0x11,     /* 告警：负载 = 人类可读的一句话（AI 板会播报提示音） */
    kLoraCommand = 0x20,   /* 控制指令：负载 = "relay1=on" */
    kLoraAck = 0x21,       /* 指令应答：负载 = "ok" 或 "err:..." */
    kLoraText = 0x30,      /* 纯文本消息（AI 板会显示在 OLED 上） */
};

/* CRC16-CCITT (MODBUS)，和远端节点保持完全一致 */
inline uint16_t LoraCrc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            if (crc & 1) {
                crc = (uint16_t)((crc >> 1) ^ 0xA001);
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

/* 组帧：返回整帧长度；缓冲区不够返回 0 */
inline size_t LoraBuildFrame(uint8_t dst, uint8_t src, uint8_t type, uint8_t seq,
                            const std::string& payload, uint8_t* out, size_t cap) {
    if (payload.size() > LORA_MAX_PAYLOAD) {
        return 0;
    }
    const size_t total = 8 + payload.size() + 2;
    if (cap < total) {
        return 0;
    }
    out[0] = LORA_SYNC0;
    out[1] = LORA_SYNC1;
    out[2] = LORA_PROTO_VER;
    out[3] = dst;
    out[4] = src;
    out[5] = type;
    out[6] = seq;
    out[7] = (uint8_t)payload.size();
    if (!payload.empty()) {
        memcpy(out + 8, payload.data(), payload.size());
    }
    const uint16_t crc = LoraCrc16(out + 2, 6 + payload.size());
    out[8 + payload.size()] = (uint8_t)(crc & 0xFF);
    out[9 + payload.size()] = (uint8_t)(crc >> 8);
    return total;
}

/* 收到一帧时回调：dst/src/type/seq + 负载 */
using LoraFrameHandler =
    std::function<void(uint8_t dst, uint8_t src, uint8_t type, uint8_t seq, const std::string& payload)>;

/*
 * 流式解析器：把 UART 收到的字节一个个喂进来，解析出完整帧。
 * 自动重新同步（找 0xAA 0x55）、检查长度和 CRC，坏帧丢弃并计数。
 */
class LoraFrameParser {
public:
    void SetHandler(LoraFrameHandler handler) { handler_ = std::move(handler); }

    uint32_t good_frames() const { return good_frames_; }
    uint32_t bad_frames() const { return bad_frames_; }

    void Feed(const uint8_t* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            FeedByte(data[i]);
        }
    }

private:
    void FeedByte(uint8_t b) {
        /* 状态 0：找同步头第一个字节 */
        if (state_ == 0) {
            if (b == LORA_SYNC0) {
                state_ = 1;
            }
            return;
        }
        if (state_ == 1) {
            state_ = (b == LORA_SYNC1) ? 2 : (b == LORA_SYNC0 ? 1 : 0);
            return;
        }
        /* 状态 2 起：按固定顺序收头部 + 负载 + CRC */
        if (buf_len_ < sizeof(buf_)) {
            buf_[buf_len_++] = b;
        } else {
            /* 溢出了，重新同步 */
            state_ = 0;
            buf_len_ = 0;
            ++bad_frames_;
            return;
        }
        if (buf_len_ < 6) {
            return; /* ver,dst,src,type,seq,len 还没收齐 */
        }
        const uint8_t ver = buf_[0];
        const uint8_t plen = buf_[5];
        if (ver != LORA_PROTO_VER || plen > LORA_MAX_PAYLOAD) {
            state_ = 0;
            buf_len_ = 0;
            ++bad_frames_;
            return;
        }
        const size_t need = 6 + plen + 2;
        if (buf_len_ < need) {
            return;
        }
        const uint16_t crc_calc = LoraCrc16(buf_, 6 + plen);
        const uint16_t crc_recv = (uint16_t)(buf_[6 + plen] | (buf_[7 + plen] << 8));
        if (crc_calc != crc_recv) {
            ++bad_frames_;
        } else {
            ++good_frames_;
            if (handler_) {
                handler_(buf_[1], buf_[2], buf_[3], buf_[4],
                         std::string(reinterpret_cast<const char*>(buf_ + 6), plen));
            }
        }
        state_ = 0;
        buf_len_ = 0;
    }

    LoraFrameHandler handler_;
    int state_ = 0;
    uint8_t buf_[6 + LORA_MAX_PAYLOAD + 2] = {};
    size_t buf_len_ = 0;
    uint32_t good_frames_ = 0;
    uint32_t bad_frames_ = 0;
};
