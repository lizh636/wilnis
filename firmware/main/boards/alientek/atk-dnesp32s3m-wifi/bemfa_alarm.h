#pragma once

#include "config.h"

#include <board.h>
#include <mqtt.h>
#include <network_interface.h>

#include <cJSON.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>

/**
 * 巴法云远程报警（MQTT）。
 *
 * 链路：小程序「声光报警」→ 云函数 bemfa → 巴法云主题 labsensor004alarm
 *       → 本机订阅 → 回调板级 TriggerAlarm() → GPIO38 声光模块响 5 秒。
 *
 * 同时把「第几次、什么来源」发布到 labsensor004event，云函数会写入 alerts，
 * 小程序详情页的告警列表就能看到时间和次数。
 */
class BemfaAlarm {
public:
    using CommandHandler = std::function<void(const std::string& cmd, bool on)>;
    using DemoHandler = std::function<void()>;
    using ValueCommandHandler = std::function<void(const std::string& cmd, const std::string& value)>;

    void SetDemoHandler(DemoHandler handler) { on_demo_ = std::move(handler); }
    void SetValueCommandHandler(ValueCommandHandler handler) { on_value_command_ = std::move(handler); }

    void Start(CommandHandler on_command) {
        if (started_) {
            return;
        }
        started_ = true;
        on_command_ = std::move(on_command);

        xTaskCreate(&BemfaAlarm::TaskEntry, "bemfa_alarm", 4096, this, 3, nullptr);
        ESP_LOGI(TAG, "远程控制已启动，订阅 %s / %s", BEMFA_CMD_TOPIC, BEMFA_CTRL_TOPIC);
    }

    /** 发布传感器数据（空气质量等）；MQTT 没连上时静默跳过。 */
    void PublishData(const std::string& payload) {
        if (mqtt_ == nullptr || !mqtt_->IsConnected()) {
            return;
        }
        mqtt_->Publish(BEMFA_DATA_TOPIC, payload, 0);
        ESP_LOGI(TAG, "已上报数据：%s", payload.c_str());
    }

    /** 发布温湿度/烟雾（独立主题，避免 128 字节限制）。 */
    void PublishEnv(const std::string& payload) {
        if (mqtt_ == nullptr || !mqtt_->IsConnected()) {
            return;
        }
        mqtt_->Publish(BEMFA_ENV_TOPIC, payload, 0);
        ESP_LOGI(TAG, "已上报环境：%s", payload.c_str());
    }

    /** 把一次报警记录发到云端；MQTT 没连上时静默跳过。 */
    void PublishEvent(int count, const char* source) {
        if (mqtt_ == nullptr || !mqtt_->IsConnected()) {
            return;
        }
        char payload[96];
        snprintf(payload, sizeof(payload), "{\"count\":%d,\"source\":\"%s\"}", count,
                 source != nullptr ? source : "unknown");
        mqtt_->Publish(BEMFA_EVENT_TOPIC, std::string(payload), 0);
        ESP_LOGI(TAG, "已上报报警事件：%s", payload);
    }

private:
    static constexpr const char* TAG = "bemfa_alarm";

    static void TaskEntry(void* arg) {
        static_cast<BemfaAlarm*>(arg)->Run();
    }

    void Run() {
        /* 掉线重连节奏（2026-11-27 修）：原来每 30 秒才巡检一次，断线最坏要 60 秒才回来，
           现场正好在那段时间点演示就会"设备离线、点了没反应"。现在：
           - 连上后每 5 秒巡检一次（断线最多 5 秒发现）
           - 连接失败 2 秒/5 秒/15 秒递进重试，DNS 抖动也能很快恢复 */
        int fail_streak = 0;
        for (;;) {
            if (mqtt_ == nullptr) {
                mqtt_ = Board::GetInstance().GetNetwork()->CreateMqtt(1);
                if (mqtt_ == nullptr) {
                    vTaskDelay(pdMS_TO_TICKS(5000));
                    continue;
                }
                mqtt_->SetKeepAlive(60);
                mqtt_->OnConnected([this]() {
                    if (mqtt_) {
                        mqtt_->Subscribe(BEMFA_CMD_TOPIC, 1);
                        mqtt_->Subscribe(BEMFA_CTRL_TOPIC, 1);
                    }
                    ESP_LOGI(TAG, "巴法云已连接，订阅 %s / %s", BEMFA_CMD_TOPIC, BEMFA_CTRL_TOPIC);
                });
                mqtt_->OnDisconnected([]() {
                    ESP_LOGW(TAG, "巴法云断开，等待自动重连");
                });
                mqtt_->OnMessage([this](const std::string& topic, const std::string& payload) {
                    HandleMessage(topic, payload);
                });
            }

            if (!mqtt_->IsConnected()) {
                const bool ok = mqtt_->Connect("bemfa.com", 9501, BEMFA_UID, "", "");
                if (!ok) {
                    fail_streak++;
                    const int wait_ms = fail_streak <= 2 ? 2000 : (fail_streak <= 5 ? 5000 : 15000);
                    ESP_LOGW(TAG, "巴法云连接失败，%d ms 后重试（连续第 %d 次）", wait_ms, fail_streak);
                    vTaskDelay(pdMS_TO_TICKS(wait_ms));
                    continue;
                }
                fail_streak = 0;
            }
            vTaskDelay(pdMS_TO_TICKS(5000));
        }
    }

    void HandleMessage(const std::string& topic, const std::string& payload) {
        ESP_LOGI(TAG, "收到 %s: %s", topic.c_str(), payload.c_str());

        cJSON* root = cJSON_Parse(payload.c_str());
        if (root == nullptr) {
            ESP_LOGW(TAG, "指令不是合法 JSON");
            return;
        }

        cJSON* cmd = cJSON_GetObjectItem(root, "cmd");
        if (cJSON_IsString(cmd)) {
            // 播放设备里预录的验收语音：不依赖云端 TTS
            if (strcmp(cmd->valuestring, "demo") == 0) {
                if (on_demo_) {
                    on_demo_();
                }
                cJSON_Delete(root);
                return;
            }
            // 屏幕表情 / 屏幕文字 / 音量 / 继电器等带字符串参数的能力
            {
                const char* c = cmd->valuestring;
                const bool value_cmd = strcmp(c, "emotion") == 0 || strcmp(c, "text") == 0 ||
                    strcmp(c, "message") == 0 || strcmp(c, "volume") == 0 ||
                    strcmp(c, "auto_voice") == 0 ||
                    strcmp(c, "relay") == 0 || strncmp(c, "relay", 5) == 0;
                if (value_cmd && on_value_command_) {
                    cJSON* value = cJSON_GetObjectItem(root, "value");
                    std::string v;
                    if (cJSON_IsString(value)) v = value->valuestring;
                    else if (cJSON_IsNumber(value)) v = std::to_string(value->valueint);
                    else if (cJSON_IsBool(value)) v = cJSON_IsTrue(value) ? "on" : "off";
                    on_value_command_(std::string(c), v);
                    cJSON_Delete(root);
                    return;
                }
            }
            cJSON* value = cJSON_GetObjectItem(root, "value");
            bool on = false;
            if (cJSON_IsBool(value)) {
                on = cJSON_IsTrue(value);
            } else if (cJSON_IsNumber(value)) {
                on = value->valueint != 0;
            } else if (cJSON_IsString(value)) {
                on = strcmp(value->valuestring, "trigger") == 0 ||
                     strcmp(value->valuestring, "on") == 0 ||
                     strcmp(value->valuestring, "true") == 0 ||
                     strcmp(value->valuestring, "1") == 0;
            }
            if (on_command_) {
                on_command_(std::string(cmd->valuestring), on);
            }
        }

        cJSON_Delete(root);
    }

    bool started_ = false;
    CommandHandler on_command_;
    DemoHandler on_demo_;
    ValueCommandHandler on_value_command_;
    std::unique_ptr<Mqtt> mqtt_;
};
