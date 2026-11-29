// ============================================================
//  云台 v7：三轴 —— 上两轴成对俯仰（镜像同步）+ 自带网页/热点
// ------------------------------------------------------------
//  轴1 偏航    PUL=IO4  DIR=IO5   直连
//  轴2 俯仰左  PUL=IO17 DIR=IO18  走滑环 1~4
//  轴3 俯仰右  PUL=IO15 DIR=IO16  走滑环 5~8
//
//  关键改动 vs v6：
//   1) 轴2/轴3 是镜像安装的一对，固件里合成"一个虚拟俯仰轴"：
//      同一物理角度 θ 同时下发 n2 = θ*spd2*S2、n3 = θ*spd3*S3，
//      两轴角速度、角加速度也按各自 spd 换算，保证同起同停、不互相对顶。
//   2) 掉线不重启：连不上就开 "Gimbal-Config" 热点，同时后台继续重试已存热点；
//      手机浏览器打开 http://192.168.4.1 就能配网 / 看状态 / 点动。
//   3) 不用 WiFiManager，配网逻辑全部自己管（没有 180 s 超时重启）。
//   4) 角度预设：save 记住当前视角，back 一键回到该视角（演示/固定机位）。
//   5) MQTT 非阻塞重连，断线时串口/网页命令照常可用。
//
//  串口命令：
//    m[1-3] <deg> [dps] [dpsdeg]  单轴绝对角（标定用，正常别单独动 2/3）
//    r[1-3] <deg> [dps] [dpsdeg]  单轴相对角
//    y <deg> [dps]                虚拟偏航绝对角
//    v <deg> [dps]                虚拟俯仰绝对角（两轴一起动）
//    p                            打印位置
//    s / z                        停 / 清零
//    save / back                  记住视角 / 回到视角
//    wifi add <ssid> <pass>       添加热点（最多 5 个）
//    wifi list / wifi reset       查看 / 清空热点
//    ?                            帮助
// ============================================================

#include <Arduino.h>
#include "soc/gpio_struct.h"
#include <WiFi.h>
#include <WebServer.h>
#include <PubSubClient.h>
#include <Preferences.h>
#include <math.h>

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
    {  4,  5, 0, 0, 0, false, 1600, 4000, 0, 0, 80.0f  },   // 轴1 偏航（28800 步/圈 = 80 步/度）
    { 17, 18, 0, 0, 0, false, 1600, 4000, 0, 0, 71.11f },   // 轴2 差动左（25600 步/圈 = 71.11 步/度）
    { 10, 11, 0, 0, 0, false, 1600, 4000, 0, 0, 71.11f },   // 轴3 差动右（实测引脚 IO10/IO11）
};

/* 差动机构（来自 gimbal_handoff 标定记录）：
   两台电机同号指令 -> 摄像头左右（pan）
   两台电机反向等量 -> 摄像头上下（tilt）
   摄像头角 = 电机角 × tiltGain，实测 1.9952 */
static float tiltGain = 1.9952f;

/* 上两轴是差动机构（不是镜像夹持）：
   pan  : s2 = +P, s3 = +P
   tilt : s2 = +T, s3 = -T
   摄像头 tilt = ((pos2 - pos3)/2)/spd × tiltGain
   摄像头 pan  = ((pos2 + pos3)/2)/spd            */

// 软限位（度）
static const float YAW_MIN   = -80.0f, YAW_MAX   =  80.0f;
static float PITCH_MIN = -90.0f, PITCH_MAX = 90.0f;   // 摄像头 tilt 软限位
static float PAN_MIN   = -90.0f, PAN_MAX   = 90.0f;   // 摄像头 pan 软限位

// ================= 巴法云 =================
const char* BEMFA_UID  = "YOUR_BEMFA_UID";
const char* CTRL_TOPIC = "labsensor004ctrl";
const char* MQTT_HOST  = "bemfa.com";
const int   MQTT_PORT  = 9501;

// ================= 网络 =================
const char* AP_SSID = "Gimbal-Config";
const int   MAX_WIFI = 5;
const unsigned long TRY_MS = 12000;      // 每个热点给 12 s
const unsigned long AP_AFTER_MS = 15000; // 掉线 15 s 就开热点，方便手机看

WiFiClient   netClient;
PubSubClient mqtt(netClient);
WebServer    server(80);
Preferences  wifiPrefs, cfgPrefs, posPrefs;

String savedSsid[MAX_WIFI];
String savedPass[MAX_WIFI];
int    savedCount = 0;

static int8_t  cand     = -1;     // 正在尝试的热点下标
static unsigned long candAt = 0;  // 下一次换热点的时间
static unsigned long downAt = 0;  // 开始掉线的时间
static unsigned long holdStaUntil = 0;  // 强制热点期间暂停自动重连（毫秒）
static bool    apOn     = false;
static unsigned long mqttAt = 0;
static unsigned long bootAt = 0;            // 本次上电时间
static unsigned long mqttDownSince = 0;     // MQTT 开始断开的时刻

static String lastSsid;          // 上次成功连上的热点：开机优先重连它

static float presetYaw   = 0.0f;
static float presetPitch = 0.0f;

// 长按点动（0=偏航，1=俯仰对）
volatile int jogDir[2] = { 0, 0 };
unsigned long jogLastMs[2] = { 0, 0 };
unsigned long jogStartMs[2] = { 0, 0 };

// ============================================================
//  步进引擎
// ============================================================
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

/* 单次步数上限：正常指令远小于这个值；出现异常角度时夹紧，避免 int32 溢出后电机狂转 */
static int32_t clampSteps(int32_t n)
{
    const int32_t MAX_STEPS = 3 * 360 * 120;   /* 约 3 圈（按 120 步/度 上限估） */
    if (n >  MAX_STEPS) return  MAX_STEPS;
    if (n < -MAX_STEPS) return -MAX_STEPS;
    return n;
}

static void startSteps(int i, int32_t n, uint32_t vmax, uint32_t accel)
{
    /* 关键：先把"上一段已走完但还没并入 pos"的行程结清，再覆盖 pending。
       loopNetwork() 在主循环的 settleAxis() 之前跑，网页/MQTT 指令可能正好落在这个窗口里，
       不结清就会把上一段行程丢掉 -> 位置和限位漂移。 */
    if (ax[i].steps <= 0 && ax[i].pending != 0) {
        ax[i].pos    += ax[i].pending;
        ax[i].pending = 0;
    }
    n = clampSteps(n);
    digitalWrite(ax[i].dir, n < 0 ? HIGH : LOW);
    delayMicroseconds(20);
    ax[i].vmax    = vmax;
    ax[i].accel   = accel;
    ax[i].freq    = 160;
    ax[i].acc     = 0;
    ax[i].steps   = (n < 0) ? -n : n;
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
}

/* 把"已经走完、但主循环还没并入 pos"的那段行程先结清。
   否则在刚走完的几毫秒内收到新指令，会拿旧 pos 当基准，把这段行程丢掉 -> 位置漂移，
   最终表现就是软限位跑到不同的物理角度。 */
static void settleAxis(int i)
{
    if (!busy(i) && ax[i].pending != 0) {
        ax[i].pos    += ax[i].pending;
        ax[i].pending = 0;
    }
}

// ============================================================
//  位置换算
// ============================================================
static float axisNowDeg(int i)
{
    int32_t pending = ax[i].pending;
    int32_t steps   = (int32_t)ax[i].steps;
    int32_t traveled = pending >= 0 ? pending - steps : pending + steps;
    return (ax[i].pos + traveled) / ax[i].spd;
}

static float yawDeg()   { return axisNowDeg(0); }
/* 摄像头 tilt（上下）角度 */
static float pitchDeg()
{
    const float p2 = axisNowDeg(1), p3 = axisNowDeg(2);
    return (p2 - p3) / 2.0f * tiltGain;
}

/* 摄像头 pan（左右，由差动产生）角度 */
static float panDeg()
{
    return (axisNowDeg(1) + axisNowDeg(2)) / 2.0f;
}

// ============================================================
//  运动命令
// ============================================================
static void moveAxisDeg(int i, float target, float dps, float accDeg)
{
    if (busy(i)) { Serial.printf(">> axis%d busy\n", i + 1); return; }
    settleAxis(i);                       /* 先结清上一段行程，再算目标 */
    float d = target - ax[i].pos / ax[i].spd;
    if (fabsf(d) < 0.05f) return;
    startSteps(i, (int32_t)lroundf(d * ax[i].spd),
               (uint32_t)(dps * ax[i].spd), (uint32_t)(accDeg * ax[i].spd));
    Serial.printf(">> axis%d -> %.2f (d=%.2f)\n", i + 1, target, d);
}

// 两个俯仰轴当成一个轴：物理角一致，速度和加速度按各自 spd 换成步频
/* 差动混控：dPan / dTilt 是"电机角"增量（tilt 要除以 tiltGain 才是摄像头角） */
static void moveMix(float dPan, float dTilt, float dps, float accDeg)
{
    if (busy(1) || busy(2)) { Serial.println(">> mix busy"); return; }
    int32_t s2 = (int32_t)lroundf((dPan + dTilt) * ax[1].spd);
    int32_t s3 = (int32_t)lroundf((dPan - dTilt) * ax[2].spd);
    if (s2 == 0 && s3 == 0) return;
    if (s2) startSteps(1, s2, (uint32_t)(dps * ax[1].spd), (uint32_t)(accDeg * ax[1].spd));
    if (s3) startSteps(2, s3, (uint32_t)(dps * ax[2].spd), (uint32_t)(accDeg * ax[2].spd));
    Serial.printf(">> mix pan=%.2f tilt=%.2f (s2=%ld s3=%ld)\n", dPan, dTilt, (long)s2, (long)s3);
}

/* 摄像头 tilt 到绝对角度（pan 不变） */
static void movePitchDeg(float target, float dps, float accDeg)
{
    if (busy(1) || busy(2)) { Serial.println(">> pitch busy"); return; }
    float d = target - pitchDeg();
    if (fabsf(d) < 0.2f) return;
    moveMix(0.0f, d / tiltGain, dps, accDeg);
    Serial.printf(">> tilt -> %.2f (d=%.2f)\n", target, d);
}

/* 摄像头 pan 到绝对角度（tilt 不变） */
static void movePanDeg(float target, float dps, float accDeg)
{
    if (busy(1) || busy(2)) { Serial.println(">> pan busy"); return; }
    float d = target - panDeg();
    if (fabsf(d) < 0.2f) return;
    moveMix(d, 0.0f, dps, accDeg);
    Serial.printf(">> pan -> %.2f (d=%.2f)\n", target, d);
}

static void stopJogAxis(int i)
{
    jogDir[i] = 0;
    if (i == 0) abortMove(0);
    else { abortMove(1); abortMove(2); }
}

static void stopJog()
{
    jogDir[0] = 0;
    jogDir[1] = 0;
    abortMove(0);
    abortMove(1);
    abortMove(2);
}

static void jogStart(int i, int dir)
{
    stopJogAxis(i);
    if ((int)jogDir[i] != dir) jogStartMs[i] = millis();
    jogDir[i]    = dir;
    jogLastMs[i] = millis();
    if (i == 0) {
        float d = dir * 360.0f;
        startSteps(0, (int32_t)lroundf(d * ax[0].spd),
                   (uint32_t)(80.0f * ax[0].spd), (uint32_t)(500.0f * ax[0].spd));
    } else {
        movePitchDeg(pitchDeg() + dir * 360.0f, 60.0f, 400.0f);
    }
}

/* 点动限位留 2 度提前量：限位检查在主循环里（约 20ms 一次），
   60 度每秒时会冲过头 1.2~1.4 度，留余量避免长期顶死在机械限位上。 */
static const float JOG_MARGIN = 2.0f;

static bool limitHit(int i, float a, int dir)
{
    if (i == 0) {
        return false;   /* 偏航（电机1）不限位：可以一直转 */
    } else {
        if (dir > 0 && a >= PITCH_MAX - JOG_MARGIN) return true;
        if (dir < 0 && a <= PITCH_MIN + JOG_MARGIN) return true;
    }
    return false;
}

static float clampYaw(float a)   { return a; }   /* 偏航不限位，不做角度钳制 */
static float clampPitch(float a) { return a < PITCH_MIN ? PITCH_MIN : (a > PITCH_MAX ? PITCH_MAX : a); }

// ============================================================
//  预设视角
// ============================================================
static void loadPreset()
{
    cfgPrefs.begin("cfg", true);
    tiltGain    = cfgPrefs.getFloat("kg", tiltGain);
    presetYaw   = cfgPrefs.getFloat("yaw", 0.0f);
    presetPitch = cfgPrefs.getFloat("pitch", 0.0f);
    cfgPrefs.end();
}

// 位置掉电保存：重启后限位仍然有效（否则每次上电 pos=0，软限位形同虚设）
static void loadPos()
{
    posPrefs.begin("pos", true);
    for (int i = 0; i < 3; i++) {
        int32_t v = posPrefs.getInt(("p" + String(i)).c_str(), 0);
        /* 兜底：NVS 掉电写坏或历史脏数据可能让上电就顶到限位/狂转，钳到 ±2 圈以内 */
        const int32_t lim = (int32_t)(ax[i].spd * 720.0f);
        if (v >  lim) v =  lim;
        if (v < -lim) v = -lim;
        ax[i].pos = v;
    }
    posPrefs.end();
    Serial.printf("[pos] 恢复位置 yaw=%.2f pitch=%.2f (a2=%.2f a3=%.2f)\n",
                  ax[0].pos / ax[0].spd,
                  (ax[1].pos / ax[1].spd - ax[2].pos / ax[2].spd) / 2.0f * tiltGain,
                  ax[1].pos / ax[1].spd, ax[2].pos / ax[2].spd);
}

/* 重启前必须先把当前位置写进 NVS。
   否则自愈重启/断电重启后 loadPos() 恢复的是旧位置，物理位置和软件角度对不上，
   软限位就会跑到不同的物理角度上（现场反馈的"下线之后限位变了"）。 */
static void savePosBeforeRestart(const char* why)
{
    for (int i = 0; i < 3; i++) {
        if (busy(i)) abortMove(i);   /* 先把已经走出的步数记进 pos，别丢掉 */
    }
    savePos();
    Serial.printf("[restart] %s：已保存位置 yaw=%.2f pitch=%.2f\n", why, yawDeg(), pitchDeg());
    delay(150);
    ESP.restart();
}

static void savePos()
{
    posPrefs.begin("pos", false);
    for (int i = 0; i < 3; i++) posPrefs.putInt(("p" + String(i)).c_str(), ax[i].pos);
    posPrefs.end();
}

// 两轴偏斜：镜像安装时 S2*a2 与 S3*a3 应该相等，差太多说明有一轴丢步/打滑
/* 差动机构没有"两轴偏斜"概念，保留字段返回 0 兼容旧前端 */
static float pairSkewDeg() { return 0.0f; }

static void savePreset()
{
    presetYaw   = yawDeg();
    presetPitch = pitchDeg();
    cfgPrefs.begin("cfg", false);
    cfgPrefs.putFloat("yaw", presetYaw);
    cfgPrefs.putFloat("pitch", presetPitch);
    cfgPrefs.putFloat("kg", tiltGain);
    cfgPrefs.end();
    Serial.printf(">> preset saved yaw=%.1f pitch=%.1f\n", presetYaw, presetPitch);
}

// ============================================================
//  统一指令入口（MQTT / 网页 / 串口都走这里）
// ============================================================
static void gimbalCommand(const String &v)
{
    if (v == "left")        { if (jogDir[0] != -1) jogStart(0, -1); else jogLastMs[0] = millis(); }
    else if (v == "right")  { if (jogDir[0] !=  1) jogStart(0,  1); else jogLastMs[0] = millis(); }
    else if (v == "up")     { if (jogDir[1] !=  1) jogStart(1,  1); else jogLastMs[1] = millis(); }
    else if (v == "down")   { if (jogDir[1] != -1) jogStart(1, -1); else jogLastMs[1] = millis(); }
    else if (v == "stopYaw")   stopJogAxis(0);
    else if (v == "stopPitch") stopJogAxis(1);
    else if (v == "stop")      stopJog();
    else if (v == "center") {
        stopJog();
        moveAxisDeg(0, 0.0f, 60.0f, 400.0f);
        movePitchDeg(0.0f, 60.0f, 400.0f);
    }
    else if (v == "save")  savePreset();
    else if (v == "back") {
        stopJog();
        moveAxisDeg(0, clampYaw(presetYaw), 60.0f, 400.0f);
        movePitchDeg(clampPitch(presetPitch), 60.0f, 400.0f);
    }
    else if (v == "zero") {
        stopJog();
        for (int i = 0; i < 3; i++) { ax[i].pos = 0; ax[i].pending = 0; ax[i].steps = 0; }
        savePos();                       /* 清零必须立刻写 NVS，否则断电后又回到旧基准 */
        Serial.println(">> zero（已写入 NVS）");
    }
    else Serial.printf(">> unknown cmd: %s\n", v.c_str());
}

// ============================================================
//  WiFi 配置存取
// ============================================================
static void loadWifiList()
{
    wifiPrefs.begin("wifi", true);
    savedCount = wifiPrefs.getInt("n", 0);
    if (savedCount < 0) savedCount = 0;
    if (savedCount > MAX_WIFI) savedCount = MAX_WIFI;
    for (int i = 0; i < savedCount; i++) {
        savedSsid[i] = wifiPrefs.getString(("s" + String(i)).c_str(), "");
        savedPass[i] = wifiPrefs.getString(("p" + String(i)).c_str(), "");
    }
    lastSsid = wifiPrefs.getString("last", "");
    wifiPrefs.end();
}

static void saveWifiList()
{
    wifiPrefs.begin("wifi", false);
    wifiPrefs.putInt("n", savedCount);
    for (int i = 0; i < MAX_WIFI; i++) {
        wifiPrefs.putString(("s" + String(i)).c_str(), i < savedCount ? savedSsid[i] : String(""));
        wifiPrefs.putString(("p" + String(i)).c_str(), i < savedCount ? savedPass[i] : String(""));
    }
    wifiPrefs.end();
}

static void saveLastSsid()
{
    wifiPrefs.begin("wifi", false);
    wifiPrefs.putString("last", lastSsid);
    wifiPrefs.end();
}

static void addWifi(const String &ssid, const String &pass)
{
    if (ssid.length() == 0) return;
    for (int i = 0; i < savedCount; i++) {
        if (savedSsid[i] == ssid) {
            savedPass[i] = pass;
            saveWifiList();
            lastSsid = ssid;
            saveLastSsid();
            Serial.printf("[wifi] updated %s\n", ssid.c_str());
            return;
        }
    }
    if (savedCount < MAX_WIFI) {
        savedSsid[savedCount] = ssid;
        savedPass[savedCount] = pass;
        savedCount++;
        saveWifiList();
        lastSsid = ssid;
        saveLastSsid();
        Serial.printf("[wifi] saved %s (%d/%d)\n", ssid.c_str(), savedCount, MAX_WIFI);
    } else {
        Serial.println("[wifi] list full");
    }
}

// ============================================================
//  网络状态机
// ============================================================
static void startAp()
{
    if (apOn) return;
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(AP_SSID);            // 开放热点，无密码
    apOn = true;
    Serial.printf("[wifi] AP \"%s\" 打开：手机连它 → http://%s\n",
                  AP_SSID, WiFi.softAPIP().toString().c_str());
}

static void stopAp()
{
    if (!apOn) return;
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    apOn = false;
    Serial.println("[wifi] AP 关闭");
}

static void beginCandidate(int i)
{
    Serial.printf("[wifi] try %s ...\n", savedSsid[i].c_str());
    WiFi.begin(savedSsid[i].c_str(), savedPass[i].c_str());
    candAt = millis();
}

static void loopNetwork()
{
    const unsigned long now = millis();

    if (WiFi.status() == WL_CONNECTED) {
        if (downAt) {
            Serial.printf("[wifi] connected %s IP=%s RSSI=%d dBm\n",
                          WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());
            downAt = 0;
            cand   = -1;
        }
        if (apOn) stopAp();
        // 记住这次连上的热点，下次上电优先重连它
        if (lastSsid != WiFi.SSID()) {
            lastSsid = WiFi.SSID();
            saveLastSsid();
            Serial.printf("[wifi] 记住热点 %s\n", lastSsid.c_str());
        }

        if (!mqtt.connected()) {
            if (mqttDownSince == 0) mqttDownSince = now;
            /* 自愈 2：WiFi 正常但 MQTT 3 分钟还连不上 -> 重启（最后手段） */
            if ((int32_t)(now - mqttDownSince) > 180000) {
                Serial.println("[self-heal] MQTT 3 分钟连不上，重启");
                savePosBeforeRestart("MQTT 自愈重启");
            }
            if (now - mqttAt > 5000) {
                mqttAt = now;
                if (mqtt.connect(BEMFA_UID)) {
                    mqtt.subscribe(CTRL_TOPIC);
                    mqttDownSince = 0;
                    Serial.println("[mqtt] connected");
                }
            }
        } else {
            mqttDownSince = 0;
        }
        mqtt.loop();
        server.handleClient();
        return;
    }

    // ---- 掉线 ----
    // 只在"刚掉线的那一刻"停一次；不能每轮都停，
    // 否则热点模式（AP）下网页发的点动/移动会在几毫秒内被自己取消，等于不能用。
    if (!downAt) { downAt = now + 1; stopJog(); }

    if (!apOn && now - downAt > AP_AFTER_MS) startAp();

    /* 自愈 1：开机 90 秒还没连上路由器，且没人在用我们的热点 -> 重启 */
    if ((int32_t)(now - bootAt) > 90000 &&
        (int32_t)(now - holdStaUntil) >= 0 &&
        (!apOn || WiFi.softAPgetStationNum() == 0)) {
        Serial.println("[self-heal] 90 秒连不上 WiFi，重启");
        savePosBeforeRestart("WiFi 自愈重启");
    }
    if (savedCount == 0) startAp();          // 没存过热点：直接开热点等配网

    if ((int32_t)(now - holdStaUntil) < 0) {
        // 被 /ap 强制热点占用期间，不去抢着连路由器
    } else if (savedCount > 0 && (int32_t)(now - candAt) >= 0) {
        cand = (cand + 1) % savedCount;
        beginCandidate(cand);
        candAt = now + TRY_MS;
    }

    server.handleClient();   // 热点开着时手机才能打开页面
    delay(5);
}

// ============================================================
//  网页：配网 + 状态 + 点动
// ============================================================
static String statusJson()
{
    String s = "{";
    s += "\"ip\":\"" + WiFi.localIP().toString() + "\",";
    s += "\"ssid\":\"" + WiFi.SSID() + "\",";
    s += "\"rssi\":" + String(WiFi.RSSI()) + ",";
    s += "\"ap\":" + String(apOn ? "true" : "false") + ",";
    s += "\"mqtt\":" + String(mqtt.connected() ? "true" : "false") + ",";
    s += "\"yaw\":" + String(yawDeg(), 2) + ",";
    s += "\"pitch\":" + String(pitchDeg(), 2) + ",";
    s += "\"pan\":" + String(panDeg(), 2) + ",";
    s += "\"a1\":" + String(axisNowDeg(0), 2) + ",";
    s += "\"a2\":" + String(axisNowDeg(1), 2) + ",";
    s += "\"a3\":" + String(axisNowDeg(2), 2) + ",";
    s += "\"skew\":" + String(pairSkewDeg(), 2) + ",";
    s += "\"kg\":" + String(tiltGain, 4) + ",";
    s += "\"preset\":[" + String(presetYaw, 1) + "," + String(presetPitch, 1) + "]";
    s += "}";
    return s;
}

static void handleRoot()
{
    String h;
    h.reserve(2400);
    h += F("<!doctype html><meta charset=utf-8>");
    h += F("<meta name=viewport content='width=device-width,initial-scale=1'>");
    h += F("<title>云台</title><style>");
    h += F("body{font-family:-apple-system,sans-serif;margin:14px;max-width:460px;background:#111;color:#eee}");
    h += F("button{font-size:18px;padding:14px 20px;margin:4px;border:0;border-radius:12px;background:#2a2a2a;color:#eee}");
    h += F("button:active{background:#3a6}input{font-size:16px;padding:9px;width:100%;box-sizing:border-box;margin:5px 0;border-radius:8px;border:1px solid #444;background:#1c1c1c;color:#eee}");
    h += F(".s{background:#1c1c1c;border-radius:10px;padding:10px;font-size:14px;line-height:1.6;margin:10px 0}");
    h += F(".k{color:#888}h3{margin:18px 0 6px;font-size:15px;color:#9ad}");
    h += F("</style>");
    h += F("<h3>云台状态</h3><div class=s id=st>读取中…</div>");
    h += F("<div id=warn class=s style='display:none;color:#f87171'>⚠ 两俯仰轴偏斜过大，可能有一轴丢步/打滑：请断电把两臂摆正后执行 z 清零。</div>");
    h += F("<h3>点动</h3>");
    h += F("<div><button onclick=go('up')>▲</button><button onclick=go('down')>▼</button></div>");
    h += F("<div><button onclick=go('left')>◀</button><button onclick=go('right')>▶</button></div>");
    h += F("<div><button onclick=go('stop')>停</button><button onclick=go('center')>回中</button></div>");
    h += F("<div><button onclick=go('save')>记住视角</button><button onclick=go('back')>回到视角</button></div>");
    h += F("<div><button onclick=\"if(confirm('把当前位置当作 0 度？只在两臂已摆正时用'))location='/cmd?c=zero'\">清零 z</button>");
    h += F("<button onclick=\"if(confirm('确定重启云台？'))location='/reboot?k=1'\">重启云台</button></div>");
    h += F("<h3>精确角度</h3>");
    h += F("<form action=/move method=get><input name=y placeholder='偏航 不限位（可填任意角度）'><input name=v placeholder='俯仰 -25~60'>");
    h += F("<button type=submit>转到</button></form>");
    h += F("<p class=k>标定：先 <b>z</b> 清零，再单轴试方向</p>");
    h += F("<div><button onclick=st(2,2)>轴2 +2</button><button onclick=st(2,-2)>轴2 -2</button></div>");
    h += F("<div><button onclick=st(3,2)>轴3 +2</button><button onclick=st(3,-2)>轴3 -2</button></div>");
    h += F("<h3>配网（最多 5 个热点）</h3>");
    h += F("<form action=/save method=post><input name=ssid placeholder='WiFi 名称（2.4G）'><input name=pass placeholder='密码'><button type=submit>保存并连接</button></form>");
    h += F("<p class=k>已保存：");
    if (savedCount == 0) h += F("（无）");
    for (int i = 0; i < savedCount; i++) { h += savedSsid[i]; h += " "; }
    h += F("</p>");
    h += F("<script>function go(c){fetch('/cmd?c='+c)}function st(i,d){fetch('/step?i='+i+'&d='+d)}");
    h += F("function up(){fetch('/status').then(r=>r.json()).then(j=>{document.getElementById('st').innerHTML=");
    h += F("'IP '+j.ip+'<br>SSID '+j.ssid+' ('+j.rssi+' dBm)<br>热点 '+(j.ap?'开':'关')+' · MQTT '+(j.mqtt?'通':'断')");
    h += F("+'<br>偏航 '+j.yaw+'° · 俯仰 '+j.pitch+'°<br>轴2 '+j.a2+'° · 轴3 '+j.a3+'°<br>预设 '+j.preset})}");
    h += F("up();setInterval(up,1000)</script>");
    h += F("<script>function chk(){fetch('/status').then(r=>r.json()).then(j=>{document.getElementById('warn').style.display=(j.skew>3?'block':'none')})}chk();setInterval(chk,2000)</script>");
    server.send(200, "text/html; charset=utf-8", h);
}

static void handleStatus()
{
    server.send(200, "application/json", statusJson());
}

static void handleSave()
{
    String s = server.arg("ssid");
    String p = server.arg("pass");
    String h;
    if (s.length() == 0) {
        h = F("<meta charset=utf-8>WiFi 名称不能为空 <a href=/>返回</a>");
    } else {
        addWifi(s, p);
        WiFi.disconnect(false, false);
        WiFi.begin(s.c_str(), p.c_str());
        candAt = millis() + TRY_MS;
        cand   = savedCount - 1;
        h = F("<meta charset=utf-8><meta http-equiv=refresh content='3;url=/'>已保存：");
        h += s;
        h += F("<br>正在连接，3 秒后返回状态页…");
    }
    server.send(200, "text/html; charset=utf-8", h);
}

static void handleCmd()
{
    String c = server.arg("c");
    gimbalCommand(c);
    /* 返回真实状态：以前不管有没有真动都回 ok，容易让人以为"按键没反应是坏了" */
    String msg = "ok " + c;
    if (busy(0) || busy(1) || busy(2)) msg += " (moving)";
    msg += " | yaw=" + String(yawDeg(), 1) + " pitch=" + String(pitchDeg(), 1);
    if (c == "left"  && limitHit(0, yawDeg(), -1)) msg += " | 已在左限位";
    if (c == "right" && limitHit(0, yawDeg(),  1)) msg += " | 已在右限位";
    if (c == "up"    && limitHit(1, pitchDeg(),  1)) msg += " | 已在上限位";
    if (c == "down"  && limitHit(1, pitchDeg(), -1)) msg += " | 已在下限位";
    server.send(200, "text/plain; charset=utf-8", msg);
}

static void handleMove()
{
    String msg;
    if (server.hasArg("y")) {
        if (busy(0)) { msg += "yaw busy; "; }
        else { moveAxisDeg(0, clampYaw(server.arg("y").toFloat()), 60.0f, 400.0f); msg += "yaw ok; "; }
    }
    if (server.hasArg("v")) {
        if (busy(1) || busy(2)) { msg += "tilt busy; "; }
        else { movePitchDeg(clampPitch(server.arg("v").toFloat()), 60.0f, 400.0f); msg += "tilt ok; "; }
    }
    if (server.hasArg("p")) {
        if (busy(1) || busy(2)) { msg += "pan busy; "; }
        else {
            float pv = server.arg("p").toFloat();
            if (pv < PAN_MIN) pv = PAN_MIN;
            if (pv > PAN_MAX) pv = PAN_MAX;
            movePanDeg(pv, 60.0f, 400.0f);
            msg += "pan ok; ";
        }
    }
    if (!msg.length()) msg = "usage: /move?y=10&v=20";
    msg += "now yaw=" + String(yawDeg(), 1) + " pitch=" + String(pitchDeg(), 1);
    server.send(200, "text/plain; charset=utf-8", msg);
}

// 单轴相对微动（标定用，i=1..3）
static void handleStep()
{
    int i = server.hasArg("i") ? server.arg("i").toInt() - 1 : 0;
    float d = server.hasArg("d") ? server.arg("d").toFloat() : 0;
    if (i < 0 || i > 2 || d == 0) { server.send(200, "text/plain", "usage: /step?i=2&d=2"); return; }
    settleAxis(i);
    moveAxisDeg(i, axisNowDeg(i) + d, 20.0f, 200.0f);
    server.send(200, "text/plain; charset=utf-8", "axis" + String(i + 1) + " step " + String(d));
}

// 强制进热点：/ap?k=1[&hold=秒]，hold 期间暂停自动重连（默认 30 秒）
static void handleForceAp()
{
    if (!server.hasArg("k")) { server.send(200, "text/plain; charset=utf-8", "用法: /ap?k=1[&hold=秒]"); return; }
    int hold = server.hasArg("hold") ? server.arg("hold").toInt() : 30;
    if (hold < 0) hold = 0;
    if (hold > 3600) hold = 3600;
    holdStaUntil = millis() + (unsigned long)hold * 1000UL;
    server.send(200, "text/plain; charset=utf-8",
                "已进入热点 Gimbal-Config，http://192.168.4.1 ，" + String(hold) + " 秒内不自动重连");
    delay(150);                       // 先把响应发出去，再断 STA
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);    // 只断 STA，不关射频
    downAt = 0;
    apOn   = false;
    startAp();
}

static void handleReboot()
{
    if (!server.hasArg("k")) { server.send(200, "text/plain; charset=utf-8", "用法: /reboot?k=1"); return; }
    server.send(200, "text/plain; charset=utf-8", "重启中…");
    savePosBeforeRestart("网页重启");
}

static void handleForget()
{
    if (!server.hasArg("k")) {
        server.send(200, "text/plain; charset=utf-8", "用法: /forget?k=1（会清空全部已保存 WiFi）");
        return;
    }
    savedCount = 0;
    saveWifiList();
    WiFi.disconnect(false, false);
    downAt = 0;
    apOn   = false;
    startAp();                        /* 清空后马上开热点，否则要等 90 秒自愈重启 */
    server.send(200, "text/plain; charset=utf-8", "wifi cleared（已开热点 Gimbal-Config）");
}

// ============================================================
//  MQTT（小程序：{"cmd":"gimbal","value":"up"}）
// ============================================================
static void onMqtt(char *topic, byte *payload, unsigned int len)
{
    String msg;
    for (unsigned int i = 0; i < len; i++) msg += (char)payload[i];

    /* 兼容 {"value":"up"} 和 {"value": "up"} 两种序列化（云函数无空格，手工/第三方可能带空格） */
    int p = msg.indexOf("\"value\"");
    if (p < 0) return;
    p = msg.indexOf(':', p);
    if (p < 0) return;
    p++;
    while (p < (int)msg.length() && (msg[p] == ' ' || msg[p] == '\t')) p++;
    if (p < (int)msg.length() && msg[p] == '"') {
        int q = msg.indexOf('"', p + 1);
        if (q < 0) return;
        gimbalCommand(msg.substring(p + 1, q));
    } else {
        int q = msg.indexOf(',', p);
        if (q < 0) q = msg.indexOf('}', p);
        if (q < 0) return;
        gimbalCommand(msg.substring(p, q));
    }
}

// ============================================================
//  串口
// ============================================================
static void help()
{
    Serial.println("m[1-3] <deg> [dps] [dpsdeg]  absolute (标定用)");
    Serial.println("r[1-3] <deg> [dps] [dpsdeg]  relative");
    Serial.println("y <deg>                      底座偏航（轴1，不限位）");
    Serial.println("v <deg>                      摄像头上下（差动 tilt）");
    Serial.println("g <deg>                      摄像头左右（差动 pan）");
    Serial.println("k <factor>                   微调差动比例 tiltGain");
    Serial.println("p/s/z                        位置/停/清零");
    Serial.println("save/back                    记住视角/回到视角");
    Serial.println("wifi add <ssid> <pass> / wifi list / wifi reset");
    Serial.println("ap                           强制进热点模式 Gimbal-Config");
    Serial.println("rb                           重启");
}

static char    lineBuf[64];
static uint8_t lineLen = 0;

static void handleLine(char *s)
{
    while (*s == ' ') s++;
    if (!*s) return;

    char  cmd = (char)tolower(*s);
    char *p   = s + 1;

    if (cmd == '?') { help(); return; }

    // ap：强制进热点模式（调试用，也可用于"没网时把云台变成独立热点"）
    if (cmd == 'a' && strncmp(p, "p", 1) == 0) {
        WiFi.setAutoReconnect(false);
        WiFi.disconnect(false, false);
        apOn = false;
        downAt = 0;
        startAp();
        Serial.println(">> 已强制进入热点模式 Gimbal-Config");
        return;
    }
    // rb：重启
    if (cmd == 'r' && strncmp(p, "b", 1) == 0) {
        Serial.println(">> 重启中…");
        savePosBeforeRestart("串口重启");
    }

    // wifi add <ssid> <pass> / wifi list / wifi reset
    if (cmd == 'w') {
        while (*p == ' ') p++;
        if (strncmp(p, "add", 3) == 0) {
            char *ssid = p + 3;
            while (*ssid == ' ') ssid++;
            char *pass = strrchr(ssid, ' ');
            if (!pass) { Serial.println(">> usage: wifi add <ssid> <password>"); return; }
            *pass++ = 0;
            while (*pass == ' ') pass++;
            addWifi(String(ssid), String(pass));
            WiFi.disconnect(false, false);
            WiFi.begin(ssid, pass);
            candAt = millis() + TRY_MS;
            cand   = savedCount - 1;
        } else if (strncmp(p, "reset", 5) == 0) {
            savedCount = 0;
            saveWifiList();
            WiFi.disconnect();
            Serial.println(">> wifi list cleared");
        } else {
            if (savedCount == 0) Serial.println(">> no wifi");
            for (int i = 0; i < savedCount; i++)
                Serial.printf("wifi%d: %s\n", i + 1, savedSsid[i].c_str());
        }
        return;
    }

    if (cmd == 'p') {
        Serial.printf("yaw: %8.2f deg  (a1 %8.2f)\n", yawDeg(), axisNowDeg(0));
        Serial.printf("pitch:%8.2f deg  (a2 %8.2f  a3 %8.2f)\n", pitchDeg(), axisNowDeg(1), axisNowDeg(2));
        Serial.printf("preset: yaw %.1f  pitch %.1f\n", presetYaw, presetPitch);
        return;
    }

    while (*p == ' ') p++;

    // save / back 必须排在 s/p/z 之前
    if (cmd == 'b' && strncmp(p, "ack", 3) == 0) { gimbalCommand("back"); return; }
    if (cmd == 's' && strncmp(p, "ave", 3) == 0) { gimbalCommand("save"); return; }
    if (cmd == 's') { stopJog(); return; }
    if (cmd == 'z') { gimbalCommand("zero"); return; }

    // 虚拟轴：y <deg> / v <deg>
    if (cmd == 'y' || cmd == 'v') {
        float a = 0, v = 60.0f;
        if (sscanf(p, "%f %f", &a, &v) < 1) { Serial.println(">> bad args"); return; }
        if (v < 1) v = 1;
        if (v > 240) v = 240;
        if (cmd == 'y') moveAxisDeg(0, clampYaw(a), v, 400.0f);
        else            movePitchDeg(clampPitch(a), v, 400.0f);
        return;
    }

    // k <factor>：微调差动比例（摄像头角/电机角），并存 NVS
    if (cmd == 'k') {
        float f = 0;
        if (sscanf(p, "%f", &f) != 1 || f <= 0) { Serial.println(">> k <factor>"); return; }
        tiltGain *= f;
        cfgPrefs.begin("cfg", false);
        cfgPrefs.putFloat("kg", tiltGain);
        cfgPrefs.end();
        Serial.printf(">> tiltGain = %.4f\n", tiltGain);
        return;
    }
    // g <deg>：摄像头左右（差动 pan）；v <deg>：摄像头上下（tilt）
    if (cmd == 'g') {
        float a = 0, v = 60.0f;
        if (sscanf(p, "%f %f", &a, &v) < 1) { Serial.println(">> bad args"); return; }
        if (a < PAN_MIN) a = PAN_MIN;
        if (a > PAN_MAX) a = PAN_MAX;
        movePanDeg(a, v, 400.0f);
        return;
    }

    if (!strchr("mrsz", cmd)) { Serial.println(">> unknown, ? for help"); return; }

    int idx = -1;
    if (*p >= '1' && *p <= '3') { idx = *p - '1'; p++; }
    if (idx < 0) idx = 0;
    if (busy(idx)) { Serial.println(">> busy, send s first"); return; }

    float a = 0, v = 90.0f, ac = 400.0f;
    int n = sscanf(p, "%f %f %f", &a, &v, &ac);
    if (n < 1) { Serial.println(">> bad args"); return; }
    if (v < 1)   v = 1;
    if (v > 240) v = 240;
    if (ac < 10) ac = 10;

    settleAxis(idx);
    float cur = axisNowDeg(idx);
    if (cmd == 'm') moveAxisDeg(idx, a, v, ac);
    else            moveAxisDeg(idx, cur + a, v, ac);
}

// ============================================================
//  setup / loop
// ============================================================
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
    hw_timer_t *tmr = timerBegin(1000000);
    timerAttachInterrupt(tmr, &onTick);
    timerAlarm(tmr, 25, true, 0);
#else
    hw_timer_t *tmr = timerBegin(0, 80, true);
    timerAttachInterrupt(tmr, &onTick, true);
    timerAlarmWrite(tmr, 25, true);
    timerAlarmEnable(tmr);
#endif

    delay(200);

    loadPreset();
    loadWifiList();
    loadPos();

    bootAt = millis();
    WiFi.persistent(false);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(false);   // 重连由本固件的 12 秒轮询负责；开着它会把强制热点模式顶掉
    WiFi.mode(WIFI_STA);
    // 优先重连"上次连上的那个"，没有再按列表顺序
    if (savedCount > 0) {
        int first = 0;
        for (int i = 0; i < savedCount; i++) {
            if (savedSsid[i] == lastSsid && lastSsid.length()) { first = i; break; }
        }
        Serial.printf("[wifi] 优先连接 %s\n", savedSsid[first].c_str());
        beginCandidate(first);
        cand   = first;
        candAt = millis() + TRY_MS;
    }

    mqtt.setServer(MQTT_HOST, MQTT_PORT);
    mqtt.setCallback(onMqtt);

    server.on("/",       handleRoot);
    server.on("/status", handleStatus);
    server.on("/save",   handleSave);
    server.on("/cmd",    handleCmd);
    server.on("/move",   handleMove);
    server.on("/step",   handleStep);
    server.on("/forget", handleForget);
    server.on("/reboot", handleReboot);
    server.on("/ap",     handleForceAp);
    server.onNotFound([]() { server.send(404, "text/plain", "not found"); });
    server.begin();

    Serial.println();
    Serial.println("== gimbal v7: 三轴 + 成对俯仰 + 网页配网 ==");
    Serial.printf("[topic] %s\n", CTRL_TOPIC);
    help();
}

void loop()
{
    static uint32_t last = 0;

    loopNetwork();

    uint32_t now = millis();
    update(now - last);
    last = now;

    for (int i = 0; i < 3; i++) settleAxis(i);   /* 走完即并入 pos */

    // 空闲 1.5 秒后把位置写进 NVS（避免频繁写 flash，也不会丢最后一段行程）
    static unsigned long idleSince = 0;
    static unsigned long lastSaveAt = 0;
    static int32_t savedPosNow[3] = {0, 0, 0};
    const bool posChanged = (ax[0].pos != savedPosNow[0] || ax[1].pos != savedPosNow[1] ||
                             ax[2].pos != savedPosNow[2]);
    bool doSave = false;
    if (!busy(0) && !busy(1) && !busy(2)) {
        if (!idleSince) idleSince = millis();
        if (millis() - idleSince > 1500) doSave = posChanged;
    } else {
        idleSince = 0;
        /* 移动过程中也定期存一次：断电/崩溃最多丢 8 秒行程，避免位置基准漂移 */
        if (posChanged && millis() - lastSaveAt > 8000) doSave = true;
    }
    if (doSave) {
        savePos();
        lastSaveAt = millis();
        for (int i = 0; i < 3; i++) savedPosNow[i] = ax[i].pos;
        Serial.printf("[pos] 已保存 yaw=%.2f pitch=%.2f\n", yawDeg(), pitchDeg());
    }

    // 两轴偏斜检查：超 3° 说明有一轴丢步/打滑，5 秒最多报一次
    static unsigned long skewLogAt = 0;
    if (millis() - skewLogAt > 5000) {
        skewLogAt = millis();
        float skew = pairSkewDeg();
        if (skew > 3.0f)
            Serial.printf("[warn] 两俯仰轴偏斜 %.1f 度（应≈0），请断电摆正两臂后执行 z 清零\n", skew);
    }

    for (int i = 0; i < 2; i++) {
        if (jogDir[i] == 0) continue;
        if (millis() - jogLastMs[i] > 1200) { stopJogAxis(i); continue; }   /* 松手/心跳丢失 -> 停 */
        if (i == 0) {
            /* 偏航不限位，但限制最长连续点动 15 秒，防止客户端丢了 stop 之后无限旋转 */
            if ((int32_t)(millis() - jogStartMs[0]) > 15000) { stopJogAxis(0); continue; }
            /* 走完这一段还按着就再续 360°，靠心跳超时兜底停 */
            if (!busy(0)) {
                const float d = (float)jogDir[0] * 360.0f;
                startSteps(0, (int32_t)lroundf(d * ax[0].spd),
                           (uint32_t)(80.0f * ax[0].spd), (uint32_t)(500.0f * ax[0].spd));
            }
            continue;
        }
        if (!busy(1) && !busy(2)) { stopJogAxis(1); continue; }
        if (limitHit(1, pitchDeg(), jogDir[1])) stopJogAxis(1);
    }

    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c == '\r' || c == '\n') {
            if (lineLen) {
                lineBuf[lineLen] = 0;
                handleLine(lineBuf);
                lineLen = 0;
            }
        } else if (lineLen < sizeof(lineBuf) - 1) {
            lineBuf[lineLen++] = c;
        }
    }
}
