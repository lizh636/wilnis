/*
 * greenhouse_esp32.ino
 * 温室环境监测与控制系统
 *
 * 主控芯片 : ESP32-WROOM-32
 * 传感器   : DHT22 (空气温湿度)
 *            BH1750 (光照强度)
 *            电容式土壤湿度传感器 (模拟输入)
 *            HC-SR04 (水箱液位，超声波测距)
 * 执行器   : LED 补光灯、水泵继电器、排风扇、蜂鸣器
 *
 * 上报方式 : WiFi HTTPS POST（access_key 鉴权）
 * 指令接收 : 每 5 秒轮询云函数 device 的 ?action=commands
 */

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <DHT.h>
#include <Wire.h>
#include <BH1750.h>

// ---------- 引脚定义 ----------
#define PIN_DHT        4
#define PIN_LED        2
#define PIN_RELAY      5
#define PIN_FAN        18
#define PIN_BUZZER     19
#define PIN_SOIL       34
#define PIN_TRIG       26
#define PIN_ECHO       27

// ---------- 阈值配置 ----------
static const float TEMP_LOW      = 18.0;   // 低于此温度开补光灯
static const float HUMI_LOW      = 40.0;   // 低于此湿度启动水泵
static const int   SOIL_DRY      = 2200;   // 土壤湿度原始值高于此值视为缺水
static const float TANK_EMPTY    = 8.0;    // 液位低于 8cm 报警

// 云开发「HTTP 访问服务」里给 device 函数配的地址，结尾停在 /device，不要带 ?action
static const char* DEVICE_ENDPOINT = "https://YOUR-ENV.service.tcloudbase.com/device";
// 小程序详情页「复制密钥」拿到的 access_key
static const char* ACCESS_KEY      = "wk_替换成你的接入密钥";

// 上报 / 拉指令的间隔。云开发免费额度是 20 万次调用/月，
// 每次上报、每次拉指令各算一次：
//   60 秒 → 各 4.3 万次/月，合计约 8.6 万次，只用掉四成额度
//   10 秒/5 秒 → 合计约 78 万次/月，免费额度直接打爆
// 想要更实时就调小，但请先算清楚额度。
static const unsigned long REPORT_INTERVAL_MS = 60000;
static const unsigned long COMMAND_POLL_MS   = 60000;

DHT dht(PIN_DHT, DHT22);
BH1750 lightMeter;

float g_temp = 0, g_humi = 0, g_lux = 0, g_level = 0;
int   g_soilRaw = 0;
unsigned long g_manualUntil = 0;   // 手动指令生效截止时间，期间不跑自动策略

bool manualActive() {
  return (long)(g_manualUntil - millis()) > 0;   // 用有符号差值，避免 millis() 回绕出错
}

// ---------- 传感器采集 ----------
void readSensors() {
  g_temp = dht.readTemperature();
  g_humi = dht.readHumidity();

  if (isnan(g_temp)) g_temp = -999;
  if (isnan(g_humi)) g_humi = -999;

  g_lux = lightMeter.readLightLevel();
  g_soilRaw = analogRead(PIN_SOIL);

  // 超声波测液位：声速 340m/s，往返距离除以 2
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  long duration = pulseIn(PIN_ECHO, HIGH, 30000);
  g_level = duration * 0.0343f / 2.0f;   // 单位 cm
}

// ---------- 控制执行 ----------
// key  : led | pump | fan | buzzer
// value: on/off | 0-100 | trigger
void applyControl(const String& key, const String& value) {
  if (key == "led") {
    digitalWrite(PIN_LED, value == "on" ? HIGH : LOW);
  } else if (key == "pump") {
    digitalWrite(PIN_RELAY, value == "on" ? HIGH : LOW);
  } else if (key == "fan") {
    int duty = constrain(value.toInt(), 0, 100);
    ledcWrite(0, map(duty, 0, 100, 0, 255));
  } else if (key == "buzzer") {
    if (value == "trigger") {
      tone(PIN_BUZZER, 2000, 300);
    }
  }
}

// ---------- 自动控制策略 ----------
void autoControl() {
  // 小程序手动下发过指令后，60 秒内不覆盖，否则自动策略每 2 秒就会把手动设置改回去
  if (manualActive()) return;

  if (g_temp < TEMP_LOW)            applyControl("led", "on");
  else                              applyControl("led", "off");

  if (g_humi < HUMI_LOW || g_soilRaw > SOIL_DRY) applyControl("pump", "on");
  else                                           applyControl("pump", "off");

  if (g_temp > 30.0)  applyControl("fan", "80");
  else if (g_temp > 26.0) applyControl("fan", "50");
  else                applyControl("fan", "0");

  if (g_level > 0 && g_level < TANK_EMPTY) applyControl("buzzer", "trigger");
}

// ---------- 数据上报 ----------
void upload() {
  if (WiFi.status() != WL_CONNECTED) return;

  String payload = String("{\"key\":\"") + ACCESS_KEY + "\",\"readings\":["
    + "{\"key\":\"temperature\",\"value\":" + String(g_temp, 2) + "},"
    + "{\"key\":\"humidity\",\"value\":"    + String(g_humi, 2) + "},"
    + "{\"key\":\"light\",\"value\":"       + String(g_lux, 0)  + "},"
    + "{\"key\":\"soil_moisture\",\"value\":" + String(g_soilRaw) + "},"
    + "{\"key\":\"water_level\",\"value\":" + String(g_level, 1) + "}]}";

  WiFiClientSecure client;
  client.setInsecure();   // 演示用：不校验证书。生产环境建议改用 client.setCACert(...)

  HTTPClient http;
  String url = String(DEVICE_ENDPOINT) + "?action=report";
  if (!http.begin(client, url)) {
    Serial.println("[upload] begin failed");
    return;
  }
  http.setTimeout(8000);
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(payload);
  if (code != 200) {
    Serial.printf("[upload] HTTP %d\n", code);
  }
  http.end();
}

// ---------- 指令轮询 ----------
// 从 {"control_key":"fan","type":"slider","value":50} 这类片段里取 value。
// 注意不能按「第一个冒号」取值：type 排在 value 前面，会取到类型。
String jsonValueField(const String& body, int from) {
  int marker = body.indexOf("\"value\":", from);
  if (marker < 0) return "";

  int i = marker + 8;   // 跳过 "value": 这 8 个字符
  while (i < (int)body.length() && (body[i] == ' ' || body[i] == '\n' || body[i] == '\r')) i++;
  if (i >= (int)body.length()) return "";

  if (body[i] == '"') {
    int end = body.indexOf('"', i + 1);
    return end < 0 ? "" : body.substring(i + 1, end);
  }

  int end = i;
  while (end < (int)body.length() && body[end] != ',' && body[end] != '}') end++;
  String value = body.substring(i, end);
  value.trim();
  if (value == "true") return "on";
  if (value == "false") return "off";
  if (value == "null") return "";
  return value;
}

void pollCommands() {
  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  String url = String(DEVICE_ENDPOINT) + "?action=commands&key=" + ACCESS_KEY;
  if (!http.begin(client, url)) return;
  http.setTimeout(8000);
  int code = http.GET();
  if (code != 200) {
    if (code > 0) Serial.printf("[cmd] HTTP %d\n", code);
    http.end();
    return;
  }

  String body = http.getString();
  http.end();

  // 返回形如 {"ok":true,"commands":[{"control_key":"fan","value":50}, ...]}
  int pos = 0;
  while (true) {
    int marker = body.indexOf("\"control_key\":", pos);
    if (marker < 0) break;

    int q1 = body.indexOf('"', marker + 14);   // "control_key": 共 14 个字符
    if (q1 < 0) break;
    int q2 = body.indexOf('"', q1 + 1);
    if (q2 < 0) break;

    String key = body.substring(q1 + 1, q2);
    String value = jsonValueField(body, q2);
    if (key.length() && value.length()) {
      Serial.println("[cmd] " + key + " = " + value);
      g_manualUntil = millis() + 60000;   // 手动优先 60 秒
      applyControl(key, value);
    }
    pos = q2 + 1;
  }
}

// ---------- 初始化与主循环 ----------
void setup() {
  Serial.begin(115200);

  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_RELAY, OUTPUT);
  pinMode(PIN_FAN, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_SOIL, INPUT);

  ledcSetup(0, 5000, 8);
  ledcAttachPin(PIN_FAN, 0);

  dht.begin();
  Wire.begin();
  lightMeter.begin();

  WiFi.begin("YOUR_SSID", "YOUR_PASSWORD");
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
    delay(500);
  }
}

void loop() {
  static unsigned long lastSample = 0;
  static unsigned long lastUpload = 0;
  static unsigned long lastPoll = 0;

  if (millis() - lastSample >= 2000) {   // 每 2 秒采样
    lastSample = millis();
    readSensors();
    autoControl();
  }

  if (millis() - lastUpload >= REPORT_INTERVAL_MS) {  // 默认 60 秒上报一次
    lastUpload = millis();
    upload();
  }

  if (millis() - lastPoll >= COMMAND_POLL_MS) {        // 默认 60 秒拉一次控制指令
    lastPoll = millis();
    pollCommands();
  }

  // 串口指令：led:on / fan:50 / buzzer:trigger
  if (Serial.available()) {
    String line = Serial.readStringUntil('\n');
    line.trim();
    int sep = line.indexOf(':');
    if (sep > 0) {
      g_manualUntil = millis() + 60000;
      applyControl(line.substring(0, sep), line.substring(sep + 1));
    }
  }

  delay(20);
}
