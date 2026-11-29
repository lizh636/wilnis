/*
 * esp32cam_bemfa_image.ino
 * ESP32-CAM 定时拍照，上传到巴法云「图云」图片主题 cam01
 *
 * 小程序端：详情页「摄像头（巴法云）」填 cam01 → 同步，就能看到最新图。
 *
 * 需要改：
 *   1. WIFI_SSID / WIFI_PASS
 *   2. BEMFA_UID（巴法云私钥）
 *   3. 如果是别的摄像头模块，改下面的引脚定义
 *
 * 依赖：Arduino-ESP32 自带的 esp_camera / HTTPClient，不需要额外库。
 */

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include "esp_camera.h"

// ---------- 需要你改 ----------
const char* WIFI_SSID = "YOUR_SSID";
const char* WIFI_PASS = "YOUR_PASSWORD";
const char* BEMFA_UID = "你的巴法云私钥";
const char* IMAGE_TOPIC = "cam01";

const unsigned long UPLOAD_INTERVAL_MS = 15000;   // 15 秒一张

// ---------- AI-Thinker ESP32-CAM 引脚 ----------
#define PWDN_GPIO_NUM     32
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM      0
#define SIOD_GPIO_NUM     26
#define SIOC_GPIO_NUM     27
#define Y9_GPIO_NUM       35
#define Y8_GPIO_NUM       34
#define Y7_GPIO_NUM       39
#define Y6_GPIO_NUM       36
#define Y5_GPIO_NUM       21
#define Y4_GPIO_NUM       19
#define Y3_GPIO_NUM       18
#define Y2_GPIO_NUM        5
#define VSYNC_GPIO_NUM    25
#define HREF_GPIO_NUM     23
#define PCLK_GPIO_NUM     22

unsigned long lastUpload = 0;

bool initCamera() {
  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sscb_sda = SIOD_GPIO_NUM;
  config.pin_sscb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_VGA;     // 640x480，图云够用
  config.jpeg_quality = 12;              // 0-63，越小越清晰
  config.fb_count = 1;

  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("[cam] init failed 0x%x\n", err);
    return false;
  }
  return true;
}

void uploadOnce() {
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) {
    Serial.println("[cam] capture failed");
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();   // 简化：不校验证书；要严格可换成根证书
  HTTPClient http;
  http.setTimeout(15000);
  if (!http.begin(client, "https://apis.bemfa.com/vb/api/v1/imagesUploadBin")) {
    Serial.println("[http] begin failed");
    esp_camera_fb_return(fb);
    return;
  }
  http.addHeader("Authorization", BEMFA_UID);
  http.addHeader("Authtopic", IMAGE_TOPIC);
  http.addHeader("Content-Type", "image/jpg");

  int code = http.POST(fb->buf, fb->len);
  String body = http.getString();
  Serial.printf("[http] %d %s\n", code, body.c_str());
  http.end();
  esp_camera_fb_return(fb);
}

void setup() {
  Serial.begin(115200);
  delay(300);

  if (!initCamera()) {
    Serial.println("camera init failed, reboot...");
    delay(3000);
    ESP.restart();
  }

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("[wifi] connecting");
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  Serial.println(WiFi.status() == WL_CONNECTED ? "[wifi] ok" : "[wifi] failed");
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    delay(1000);
    return;
  }
  if (millis() - lastUpload >= UPLOAD_INTERVAL_MS) {
    lastUpload = millis();
    uploadOnce();
  }
  delay(20);
}
