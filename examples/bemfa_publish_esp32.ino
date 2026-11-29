/*
 * bemfa_publish_esp32.ino
 * 把传感器数据发布到巴法云主题，小程序端由云函数 bemfa 拉取后显示。
 *
 * 依赖库：PubSubClient（Arduino 库管理器搜索安装）
 * 接线：按你的传感器接，下面用模拟数据，替换 readTemperature()/readSmoke() 即可。
 *
 * 巴法云连接要点：
 *   - 服务器 bemfa.com，普通端口 9501（TLS 用 9503）
 *   - MQTT clientId 用「用户私钥」（控制台可查）
 *   - 主题名只能字母数字，建议以 004 结尾（传感器类型）
 */

#include <WiFi.h>
#include <PubSubClient.h>

// ---------- 需要你改的地方 ----------
const char* WIFI_SSID  = "YOUR_SSID";
const char* WIFI_PASS  = "YOUR_PASSWORD";
const char* BEMFA_UID  = "你的巴法云用户私钥";
const char* BEMFA_TOPIC = "lab001";      // 与小程序详情页里填的主题一致

const char* MQTT_HOST = "bemfa.com";
const uint16_t MQTT_PORT = 9501;

const unsigned long PUBLISH_INTERVAL_MS = 30000;   // 30 秒发一次
const int RELAY_PIN = 5;                            // 可选：接收控制指令的继电器

WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

unsigned long lastPublish = 0;

// 模拟传感器；接真实传感器后替换这两个函数
float readTemperature() {
  return 24.0 + (random(0, 40) / 10.0);
}

int readSmoke() {
  return random(0, 200);
}

// 收到巴法云下发的消息（小程序或控制台发的）
void onMessage(char* topic, byte* payload, unsigned int len) {
  char buf[128];
  unsigned int n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
  memcpy(buf, payload, n);
  buf[n] = '\0';
  Serial.printf("[mqtt] %s -> %s\n", topic, buf);

  // 小程序下发的指令：{"cmd":"fan","type":"switch","value":true}
  if (strstr(buf, "\"cmd\"") != NULL) {
    bool isOn = strstr(buf, "\"value\":true") != NULL;
    if (strstr(buf, "\"cmd\":\"fan\"") != NULL) {
      digitalWrite(RELAY_PIN, isOn ? HIGH : LOW);   // 示例：风扇/继电器
    } else if (strstr(buf, "\"cmd\":\"alarm\"") != NULL) {
      Serial.println("[cmd] alarm");
    }
    return;
  }

  // 兼容控制台直接发 on/off
  if (strcmp(buf, "on") == 0) {
    digitalWrite(RELAY_PIN, HIGH);
  } else if (strcmp(buf, "off") == 0) {
    digitalWrite(RELAY_PIN, LOW);
  }
}

void connectMqtt() {
  if (mqtt.connected()) return;
  // clientId 用用户私钥；用户名密码留空即可
  if (mqtt.connect(BEMFA_UID)) {
    Serial.println("[mqtt] connected");
    mqtt.subscribe(BEMFA_TOPIC);
    // 订阅命令主题：数据主题名 + cmd
    String cmdTopic = String(BEMFA_TOPIC) + "cmd";
    mqtt.subscribe(cmdTopic.c_str());
  } else {
    Serial.printf("[mqtt] failed rc=%d\n", mqtt.state());
    delay(2000);
  }
}

void publishReadings() {
  float temperature = readTemperature();
  int smoke = readSmoke();

  // 巴法云单条消息上限 128 字节：短 key（t/s）由云函数映射回完整 key
  String msg = String("{\"t\":") + String(temperature, 1)
    + ",\"s\":" + String(smoke) + "}";

  bool ok = mqtt.publish(BEMFA_TOPIC, msg.c_str());
  Serial.printf("[mqtt] publish %s -> %s\n", ok ? "ok" : "fail", msg.c_str());
}

void setup() {
  Serial.begin(115200);
  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, LOW);
  randomSeed(analogRead(0));

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("[wifi] connecting");
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMessage);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    delay(1000);
    return;
  }

  connectMqtt();
  mqtt.loop();

  if (millis() - lastPublish >= PUBLISH_INTERVAL_MS) {
    lastPublish = millis();
    publishReadings();
  }
}
