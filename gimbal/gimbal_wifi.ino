#include <Arduino.h>
#include "soc/gpio_struct.h"
#include <WiFi.h>
#include <WiFiManager.h>
#include <PubSubClient.h>
#include <Preferences.h>

// ============================================================
//  云台 v6：三轴命令控制（每轴独立步/度）
//  轴1 偏航  PUL=IO4  DIR=IO5   直连
//  轴2 俯仰左 PUL=IO17 DIR=IO18  走滑环 1~4
//  轴3 俯仰右 PUL=IO15 DIR=IO16  走滑环 5~8
//
//  命令：m[轴] <deg> [dps] [dps2] / r[轴] ... / p[轴] / s[轴] / z[轴] / ?
// ============================================================

static const uint32_t TICK_HZ = 40000;

struct Axis {
    uint8_t  pul, dir;
    volatile int32_t  steps;
    volatile uint32_t freq;
    volatile uint32_t acc;
    volatile bool     low;
    uint32_t vmax, accel;
    int32_t  pos;
    int32_t  pending;
    float    spd;        // 步/度（每轴单独标定）
};

static Axis ax[3] = {
    {  4,  5, 0, 0, 0, false, 1600, 4000, 0, 0, 80.0f },    // 轴1
    { 17, 18, 0, 0, 0, false, 1600, 4000, 0, 0, 71.11f },   // 轴2
    { 15, 16, 0, 0, 0, false, 1600, 4000, 0, 0, 80.0f },    // 轴3
};

// ================= WiFi + 巴法云 =================
const char* BEMFA_UID  = "YOUR_BEMFA_UID";
const char* CTRL_TOPIC = "labsensor004ctrl";
const char* MQTT_HOST  = "bemfa.com";
const int   MQTT_PORT  = 9501;

WiFiClient   netClient;
PubSubClient mqtt(netClient);
WiFiManager  wm;
Preferences  wifiPrefs;
const int    MAX_WIFI = 5;
String       savedSsid[MAX_WIFI];
String       savedPass[MAX_WIFI];
int          savedCount = 0;

// 长按点动：每个轴独立，轴0=偏航，轴1=俯仰
volatile int jogDir[2] = {0, 0};          // 0=停，-1/+1=方向
unsigned long jogLastMs[2] = {0, 0};


void IRAM_ATTR onTick()
{
    for (int i = 0; i < 3; i++)
        if (ax[i].low) { GPIO.out_w1ts = (1u << ax[i].pul); ax[i].low = false; }

    for (int i = 0; i < 3; i++) {
        if (ax[i].steps <= 0) continue;
        ax[i].acc += ax[i].freq;
        if (ax[i].acc >= TICK_HZ) {
            ax[i].acc -= TICK_HZ;
            GPIO.out_w1tc = (1u << ax[i].pul);
            ax[i].low  = true;
            ax[i].steps--;
        }
    }
}

static inline bool busy(int i) { return ax[i].steps > 0; }

static void startSteps(int i, int32_t n, uint32_t vmax, uint32_t accel)
{
    digitalWrite(ax[i].dir, n < 0 ? HIGH : LOW);
    delayMicroseconds(20);
    ax[i].vmax  = vmax;
    ax[i].accel = accel;
    ax[i].freq  = 160;
    ax[i].acc   = 0;
    ax[i].steps = (n < 0) ? -n : n;
    ax[i].pending = n;
}

static void update(uint32_t dt_ms)
{
    float dt = dt_ms / 1000.0f;
    for (int i = 0; i < 3; i++) {
        if (ax[i].steps <= 0) { ax[i].freq = 0; continue; }
        float v = ax[i].freq, s = ax[i].steps;
        float stop = (v * v) / (2.0f * ax[i].accel);

        if (s <= stop) v -= ax[i].accel * dt;
        else           v += ax[i].accel * dt;

        if (v > ax[i].vmax) v = ax[i].vmax;
        if (v < 160)        v = 160;
        ax[i].freq = (uint32_t)v;
    }
}

static void abortMove(int i)
{
    if (!busy(i)) return;
    int32_t rem  = ax[i].steps;
    int32_t done = ax[i].pending - (ax[i].pending > 0 ? rem : -rem);
    ax[i].pos += done;
    ax[i].steps   = 0;
    ax[i].freq    = 0;
    ax[i].pending = 0;
    Serial.printf(">> axis%d stopped at %.2f deg\n", i + 1, ax[i].pos / ax[i].spd);
}

static void stopJogAxis(int i)
{
    if (jogDir[i] != 0) jogDir[i] = 0;
    abortMove(i);
}

static void stopJog()
{
    jogDir[0] = 0;
    jogDir[1] = 0;
    abortMove(0);
    abortMove(1);
}

// 只拦“继续往外走”；已经到限位时允许反向回走
static bool jogAtLimit(int i, float angle, int dir) {
    if (i == 0) {
        if (dir > 0 && angle >= 80.0f) return true;
        if (dir < 0 && angle <= -80.0f) return true;
    } else {
        if (dir > 0 && angle >= 60.0f) return true;
        if (dir < 0 && angle <= -25.0f) return true;
    }
    return false;
}

static void startJogAxis(int i, int dir) {
    stopJogAxis(i);
    jogDir[i] = dir;
    jogLastMs[i] = millis();
    // 一次连续走，最多 360°，到软限位/松手就停
    moveRelDeg(i, dir * 360.0f, 80.0f, 500.0f);
}

static void moveToDeg(int i, float deg, float dps, float dps2)
{
    float cur = ax[i].pos / ax[i].spd;
    float d   = deg - cur;
    if (fabsf(d) < 0.05f) { Serial.println(">> already there"); return; }
    startSteps(i, (int32_t)(d * ax[i].spd),
               (uint32_t)(dps * ax[i].spd),
               (uint32_t)(dps2 * ax[i].spd));
    Serial.printf(">> axis%d goto %.2f deg (delta %.2f)\n", i + 1, deg, d);
}

static void moveRelDeg(int i, float deg, float dps, float dps2)
{
    if (fabsf(deg) < 0.05f) { Serial.println(">> zero move"); return; }
    startSteps(i, (int32_t)(deg * ax[i].spd),
               (uint32_t)(dps * ax[i].spd),
               (uint32_t)(dps2 * ax[i].spd));
    Serial.printf(">> axis%d move %.2f deg\n", i + 1, deg);
}

static void printPos(int i)
{
    Serial.printf("axis%d: %8.2f deg  (%7ld steps)  %s\n", i + 1,
                  ax[i].pos / ax[i].spd, (long)ax[i].pos,
                  busy(i) ? "moving" : "idle");
}

static void help()
{
    Serial.println("m[1-3] <deg> [dps] [dps2]  absolute");
    Serial.println("r[1-3] <deg> [dps] [dps2]  relative");
    Serial.println("p[1-3]  position   s[1-3]  stop   z[1-3]  zero");
    Serial.println("wifi add <ssid> <password>   查看已保存热点");
}

// 小程序消息：{"cmd":"gimbal","value":"left"}
void onMqtt(char* topic, byte* payload, unsigned int len) {
    String msg;
    for (unsigned int i = 0; i < len; i++) msg += (char)payload[i];

    int p = msg.indexOf("\"value\":\"");
    if (p < 0) return;
    p += 9;
    int q = msg.indexOf("\"", p);
    if (q < 0) return;
    String value = msg.substring(p, q);

    // 同一个方向重复到达 = 长按心跳，不重新起步
    if (value == "left")  { if (jogDir[0] != -1) startJogAxis(0, -1); else jogLastMs[0] = millis(); }
    if (value == "right") { if (jogDir[0] !=  1) startJogAxis(0,  1); else jogLastMs[0] = millis(); }
    // 俯仰：正值=上，负值=下
    if (value == "up")    { if (jogDir[1] !=  1) startJogAxis(1,  1); else jogLastMs[1] = millis(); }
    if (value == "down")  { if (jogDir[1] != -1) startJogAxis(1, -1); else jogLastMs[1] = millis(); }
    if (value == "stopYaw")   { stopJogAxis(0); }
    if (value == "stopPitch") { stopJogAxis(1); }
    if (value == "stop")      { stopJog(); }
    if (value == "center") {
        stopJog();
        moveToDeg(0, 0.0f, 60.0f, 400.0f);
        moveToDeg(1, 0.0f, 60.0f, 400.0f);
    }
}

void loadWifiList() {
    wifiPrefs.begin("wifi", true);
    savedCount = wifiPrefs.getInt("n", 0);
    if (savedCount < 0) savedCount = 0;
    if (savedCount > MAX_WIFI) savedCount = MAX_WIFI;
    for (int i = 0; i < savedCount; i++) {
        savedSsid[i] = wifiPrefs.getString(("s" + String(i)).c_str(), "");
        savedPass[i] = wifiPrefs.getString(("p" + String(i)).c_str(), "");
    }
    wifiPrefs.end();
}

void saveWifiList() {
    wifiPrefs.begin("wifi", false);
    wifiPrefs.putInt("n", savedCount);
    for (int i = 0; i < MAX_WIFI; i++) {
        wifiPrefs.putString(("s" + String(i)).c_str(), i < savedCount ? savedSsid[i] : String(""));
        wifiPrefs.putString(("p" + String(i)).c_str(), i < savedCount ? savedPass[i] : String(""));
    }
    wifiPrefs.end();
}

void addWifi(const String &ssid, const String &pass) {
    if (ssid.length() == 0) return;
    for (int i = 0; i < savedCount; i++) {
        if (savedSsid[i] == ssid) {
            savedPass[i] = pass;
            saveWifiList();
            Serial.printf("[wifi] updated %s\n", ssid.c_str());
            return;
        }
    }
    if (savedCount < MAX_WIFI) {
        savedSsid[savedCount] = ssid;
        savedPass[savedCount] = pass;
        savedCount++;
        saveWifiList();
        Serial.printf("[wifi] saved %s (%d/%d)\n", ssid.c_str(), savedCount, MAX_WIFI);
    } else {
        Serial.println("[wifi] list full");
    }
}

bool connectSavedWifi() {
    WiFi.mode(WIFI_STA);
    for (int i = 0; i < savedCount; i++) {
        if (savedSsid[i].length() == 0) continue;
        Serial.printf("[wifi] try %s ...\n", savedSsid[i].c_str());
        WiFi.begin(savedSsid[i].c_str(), savedPass[i].c_str());
        unsigned long start = millis();
        while (WiFi.status() != WL_CONNECTED && millis() - start < 6000) {
            delay(200);
        }
        if (WiFi.status() == WL_CONNECTED) {
            Serial.printf("[wifi] ok %s IP=%s\n", savedSsid[i].c_str(), WiFi.localIP().toString().c_str());
            return true;
        }
        WiFi.disconnect();
        delay(100);
    }
    return false;
}

void setupNetwork() {
    WiFi.setSleep(false);
    loadWifiList();

    // 第一次升级到多热点固件时，把 WiFiManager 原有的一条记录导入列表
    if (savedCount == 0) {
        String oldSsid = wm.getWiFiSSID(true);
        String oldPass = wm.getWiFiPass(true);
        if (oldSsid.length() > 0) addWifi(oldSsid, oldPass);
    }

    // 先试已保存的最多 5 个热点；都不行才开配网
    bool ok = connectSavedWifi();
    if (!ok) {
        Serial.println("[wifi] no saved network, open Gimbal-Config");
        // 第一次上电：手机连 "Gimbal-Config" 热点，打开 192.168.4.1 配网
        wm.setConfigPortalTimeout(180);
        wm.setDebugOutput(false);
        if (!wm.autoConnect("Gimbal-Config")) {
            Serial.println("[wifi] config timeout, restart");
            delay(1000);
            ESP.restart();
        }
        // 配网成功后，把这次 SSID/密码追加进最多 5 条记录
        String ssid = wm.getWiFiSSID(true);
        String pass = wm.getWiFiPass(true);
        addWifi(ssid, pass);
    }

    Serial.print("[wifi] connected, IP=");
    Serial.println(WiFi.localIP());

    mqtt.setServer(MQTT_HOST, MQTT_PORT);
    mqtt.setCallback(onMqtt);
}

void loopNetwork() {
    if (WiFi.status() != WL_CONNECTED) {
        WiFi.reconnect();
        delay(10);
        return;
    }
    if (!mqtt.connected()) {
        stopJog();
        if (mqtt.connect(BEMFA_UID)) {
            mqtt.subscribe(CTRL_TOPIC);
            Serial.println("[mqtt] connected");
        } else {
            delay(1000);
            return;
        }
    }
    mqtt.loop();
}

static char    lineBuf[48];
static uint8_t lineLen = 0;

static void handleLine(char *s)
{
    while (*s == ' ') s++;
    if (!*s) return;

    char  cmd = tolower(*s);
    char *p   = s + 1;

    // 串口添加热点：wifi add <ssid> <password>
    if (cmd == 'w') {
        while (*p == ' ') p++;
        if (strncmp(p, "add", 3) == 0) {
            char *ssid = p + 3;
            while (*ssid == ' ') ssid++;
            char *pass = strchr(ssid, ' ');
            if (pass == nullptr) { Serial.println(">> usage: wifi add <ssid> <password>"); return; }
            *pass++ = 0;
            while (*pass == ' ') pass++;
            addWifi(String(ssid), String(pass));
        } else {
            for (int i = 0; i < savedCount; i++) Serial.printf("wifi%d: %s\n", i + 1, savedSsid[i].c_str());
        }
        return;
    }

    if (cmd == '?') { help(); return; }
    if (!strchr("mrszp", cmd)) { Serial.println(">> unknown, ? for help"); return; }

    while (*p == ' ') p++;

    int idx = -1;
    if (*p >= '1' && *p <= '3') { idx = *p - '1'; p++; }

    if (cmd == 'p') {
        if (idx < 0) for (int i = 0; i < 3; i++) printPos(i);
        else         printPos(idx);
        return;
    }
    if (cmd == 's') {
        if (idx < 0) for (int i = 0; i < 3; i++) abortMove(i);
        else         abortMove(idx);
        return;
    }
    if (cmd == 'z') {
        if (idx < 0) for (int i = 0; i < 3; i++) { if (!busy(i)) ax[i].pos = 0; else Serial.printf(">> axis%d busy\n", i + 1); }
        else { if (busy(idx)) Serial.printf(">> axis%d busy\n", idx + 1); else ax[idx].pos = 0; }
        Serial.println(">> zero done");
        return;
    }

    if (idx < 0) idx = 0;
    if (busy(idx)) { Serial.println(">> busy, send s first"); return; }

    float a = 0, v = 90.0f, ac = 400.0f;
    int n = sscanf(p, "%f %f %f", &a, &v, &ac);
    if (n < 1) { Serial.println(">> bad args"); return; }
    if (v < 1)   v = 1;
    if (v > 240) v = 240;
    if (ac < 10) ac = 10;

    if (cmd == 'm') moveToDeg(idx, a, v, ac);
    else            moveRelDeg(idx, a, v, ac);
}

void setup()
{
    Serial.begin(115200);

    for (int i = 0; i < 3; i++) {
        pinMode(ax[i].pul, OUTPUT);
        pinMode(ax[i].dir, OUTPUT);
        GPIO.out_w1ts = (1u << ax[i].pul);
        digitalWrite(ax[i].dir, LOW);
    }

#if ESP_ARDUINO_VERSION_MAJOR >= 3
    // Arduino-ESP32 3.x：定时器频率直接写 1 MHz
    hw_timer_t *tmr = timerBegin(1000000);
    timerAttachInterrupt(tmr, &onTick);
    timerAlarm(tmr, 25, true, 0);
#else
    // Arduino-ESP32 2.0.x：80 MHz / 80 = 1 MHz，每 25 tick = 25 µs
    hw_timer_t *tmr = timerBegin(0, 80, true);
    timerAttachInterrupt(tmr, &onTick, true);
    timerAlarmWrite(tmr, 25, true);
    timerAlarmEnable(tmr);
#endif

    delay(200);

    setupNetwork();

    Serial.println();
    Serial.println("== gimbal v9: WiFi + MQTT ==");
    Serial.print("[topic] "); Serial.println(CTRL_TOPIC);
    help();
    printPos(0); printPos(1); printPos(2);
}

void loop()
{
    static uint32_t last = 0;

    loopNetwork();

    uint32_t now = millis();
    update(now - last);
    last = now;

    for (int i = 0; i < 3; i++)
        if (!busy(i) && ax[i].pending != 0) { ax[i].pos += ax[i].pending; ax[i].pending = 0; }

    // 两轴独立连续点动：限位/心跳超时才停
    for (int i = 0; i < 2; i++) {
        if (jogDir[i] == 0) continue;
        if (millis() - jogLastMs[i] > 1200) {
            stopJogAxis(i);
            continue;
        }
        if (!busy(i)) { stopJogAxis(i); continue; }
        int32_t pending = ax[i].pending;
        uint32_t steps = ax[i].steps;
        int32_t traveled = pending >= 0 ? pending - (int32_t)steps : pending + (int32_t)steps;
        float angle = (ax[i].pos + traveled) / ax[i].spd;
        if (jogAtLimit(i, angle, jogDir[i])) stopJogAxis(i);
    }

    while (Serial.available()) {
        char c = Serial.read();
        if (c == '\r' || c == '\n') {
            if (lineLen) {
                lineBuf[lineLen] = 0;
                Serial.printf("rx: %s\n", lineBuf);
                handleLine(lineBuf);
                lineLen = 0;
            }
        } else if (lineLen < sizeof(lineBuf) - 1) {
            lineBuf[lineLen++] = c;
        }
    }
}
