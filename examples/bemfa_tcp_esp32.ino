/*
 * bemfa_tcp_esp32.ino
 * 巴法云 TCP 协议版：上报传感器数据 + 接收小程序控制指令
 *
 * 为什么用 TCP 版：你们的主题 labsensor004 是 TCP 类型，MQTT 连不上。
 * 巴法云 TCP：bemfa.com:8344，每条指令以 \r\n 结尾，60 秒内要有心跳。
 *
 * 主题约定：
 *   数据主题  labsensor004     设备发布读数
 *   命令主题  labsensor004cmd  设备订阅，小程序控制指令从这里下来
 */

#include <WiFi.h>

// ---------- 需要你改的地方 ----------
const char* WIFI_SSID   = "YOUR_SSID";
const char* WIFI_PASS   = "YOUR_PASSWORD";
const char* BEMFA_UID   = "你的巴法云用户私钥";
const char* DATA_TOPIC  = "labsensor004";
const char* CMD_TOPIC   = "labsensor004cmd";

const char* TCP_HOST = "bemfa.com";
const uint16_t TCP_PORT = 8344;

const int PIN_SMOKE = 34;    // 模拟量烟雾
const int PIN_RELAY = 5;     // 区域断电/继电器
const int PIN_FAN   = 18;    // 排风扇
const int PIN_BUZZER = 19;   // 本地报警

const unsigned long PUBLISH_INTERVAL_MS = 30000;
const unsigned long HEARTBEAT_MS = 50000;
const int SMOKE_ALARM = 1800;   // 离线本地兜底阈值

WiFiClient client;

unsigned long lastPublish = 0;
unsigned long lastHeartbeat = 0;
unsigned long lastReconnect = 0;

bool powerState = false;
int fanState = 0;

// ---------- 硬件动作 ----------
void applyCommand(const String& key, bool on) {
  if (key == "power") {
    powerState = on;
    digitalWrite(PIN_RELAY, on ? HIGH : LOW);
  } else if (key == "fan") {
    fanState = on ? 100 : 0;
    digitalWrite(PIN_FAN, on ? HIGH : LOW);
  } else if (key == "alarm") {
    digitalWrite(PIN_BUZZER, on ? HIGH : LOW);
  }
  Serial.printf("[cmd] %s -> %s\n", key.c_str(), on ? "on" : "off");
}

// ---------- 巴法云 TCP ----------
void connectBemfa() {
  if (client.connected()) return;
  Serial.print("[tcp] connecting");
  if (!client.connect(TCP_HOST, TCP_PORT)) {
    Serial.println(" failed");
    return;
  }
  Serial.println(" ok");
  // 订阅命令主题
  client.print(String("cmd=1&uid=") + BEMFA_UID + "&topic=" + CMD_TOPIC + "\r\n");
  lastHeartbeat = millis();
}

void publishReadings() {
  int smoke = analogRead(PIN_SMOKE);
  float temperature = 24.0 + (random(0, 30) / 10.0);   // 接真实传感器后替换

  // 巴法云单条消息上限 128 字节：用短 key，云函数会映射回完整 key
  // t=temperature h=humidity s=smoke ps=power_state fs=fan_state
  String msg = String("{\"t\":") + String(temperature, 1)
    + ",\"h\":55"
    + ",\"s\":" + String(smoke)
    + ",\"ps\":" + (powerState ? "true" : "false")
    + ",\"fs\":" + String(fanState)
    + "}";

  client.print(String("cmd=2&uid=") + BEMFA_UID + "&topic=" + DATA_TOPIC + "&msg=" + msg + "\r\n");
  Serial.printf("[tcp] publish %s\n", msg.c_str());
}

// 解析形如 cmd=1&uid=...&topic=...&msg={"cmd":"fan","value":true} 的行
void handleLine(String line) {
  line.trim();
  if (!line.length()) return;
  if (line.startsWith("cmd=1&res=") || line.startsWith("cmd=2&res=") || line.startsWith("cmd=0&res=")) return;

  int msgAt = line.indexOf("msg=");
  if (msgAt < 0) return;
  String payload = line.substring(msgAt + 4);
  Serial.printf("[tcp] in: %s\n", payload.c_str());

  // 简单解析，不引入 JSON 库；接真实指令时建议换成 ArduinoJson
  int cmdAt = payload.indexOf("\"cmd\":\"");
  if (cmdAt < 0) return;
  int cmdEnd = payload.indexOf('"', cmdAt + 7);
  String key = payload.substring(cmdAt + 7, cmdEnd);
  bool on = payload.indexOf("\"value\":true") >= 0
    || payload.indexOf("\"value\":1") >= 0
    || payload.indexOf("\"value\":\"on\"") >= 0;
  applyCommand(key, on);
}

void readIncoming() {
  static String buffer = "";
  while (client.available()) {
    char c = client.read();
    if (c == '\n') {
      handleLine(buffer);
      buffer = "";
    } else if (c != '\r') {
      buffer += c;
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_RELAY, OUTPUT);
  pinMode(PIN_FAN, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_RELAY, LOW);
  digitalWrite(PIN_FAN, LOW);
  digitalWrite(PIN_BUZZER, LOW);

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("[wifi] connecting");
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    delay(1000);
    return;
  }

  // 断线重连（5 秒一次，避免刷屏）
  if (!client.connected() && millis() - lastReconnect > 5000) {
    lastReconnect = millis();
    connectBemfa();
  }

  if (client.connected()) {
    readIncoming();

    if (millis() - lastHeartbeat >= HEARTBEAT_MS) {
      lastHeartbeat = millis();
      client.print("ping\r\n");
    }

    if (millis() - lastPublish >= PUBLISH_INTERVAL_MS) {
      lastPublish = millis();
      publishReadings();
    }
  } else {
    // 断网兜底：本地烟雾超限直接报警，不依赖云端
    int smoke = analogRead(PIN_SMOKE);
    digitalWrite(PIN_BUZZER, smoke > SMOKE_ALARM ? HIGH : LOW);
  }

  delay(20);
}
