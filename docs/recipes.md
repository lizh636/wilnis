# 常见改动手册

改完任何一项，都按 [verification.md](verification.md) 过一遍。

## 1. 加一条云端控制命令

1. 云函数 `cloudbase/cloudfunctions/bemfa/index.js`：在 `DEVICE_COMMANDS` 的 `_cmd` 映射里加一项，
   转发到巴法云 `*ctrl` 或 `*alarm` 主题；
2. 固件 `firmware/.../atk_dnesp32s3m.cc` 的 MQTT 分发处（搜 `auto_voice`）加分支；
3. 如果动作要经过离线板，**必须走声学桥**，不能静默改账本——见 [acoustic-bridge.md](acoustic-bridge.md)；
4. 小程序 `miniprogram/pages/detail/detail.vue` 加按钮；
5. 用 `docs/verification.md` 里的串口监听脚本确认日志。

## 2. 改传感器阈值

改 `firmware/main/boards/alientek/atk-dnesp32s3m-wifi/config.h`：

| 宏 | 含义 |
|---|---|
| `WATER_ALARM_PCT` | 积水报警阈值 |
| `AIR_*_THRESHOLD` / `AIR_*_HYST` | 空气质量分级与回差 |
| `SMOKE_ALARM_LEVEL` / `SMOKE_*` | 烟雾报警等级与消抖 |
| `TEMP_HIGH_C` / `HUMI_HIGH_PCT` | 温湿度告警线 |

改完重新编译烧录，按 verification 的传感器项验证回差不会反复抖。

## 3. 加一个演示场景

`atk_dnesp32s3m.cc` 里 `PlayDemoScene()` 是场景表（s1~s5），流程是：
**进入场景 → 播报/动作 → `DemoAlarmAfterVoice()` 6.3 秒后报警 → 12 秒收尾复位**。
新增场景时注意：

- 场景号目前用 `demo_mode_` 表示，负数表示不在演示态；
- 收尾必须按真实传感器状态复位，并调用 `SayAllClose()` 或 `VoiceCloseChannels()` 断开离线板；
- 不要让场景 3/4 联动 CH4（否则会多喊一句「打开第四路」，见 pitfalls #42 附近）。

## 4. 加/换预录语音

1. 用任意 TTS（或录音）生成 OGG，采样率与现有文件一致；
2. 放到 `firmware/main/assets/locales/zh-CN/`（文件名小写、无空格）；
3. 重新编译；`scripts/gen_lang.py` 会自动生成 `lang_config.h` 常量（命名规则见脚本）；
4. 在 `atk_dnesp32s3m.cc` 里引用 `Lang::Sounds::OGG_xxx`。

注意：本项目**不使用 TTS 运行时合成**，只用板载预录文件——现场没有电脑。

## 5. 改声学桥的时序

`atk_dnesp32s3m.cc` 里 `SpeakAcousticPair()` / `SayAllClose()` / `VoiceReserve` 一带：

- 「你好小宝」后固定等 **3.3 秒**才播命令词（离线板的窗口）；
- 两段唤醒词不能叠播，靠 `VoiceReserve` 原子抢占；
- 改时序前先读 pitfalls 里「半句唤醒词」「补播当前状态」两条。

## 6. 改 BEMFA 主题

`config.h` 的 `BEMFA_*_TOPIC` 与云函数 `bemfa/index.js` 里的主题常量必须同步改，否则收发对不上。
主题名只是示例（`labsensor004*`），可以用你自己的命名。

## 7. 换 WiFi / 重新配网

- 感知板：串口 `wifi add <ssid> <password>`（保存到 NVS，最多 5 个热点）；
- 云台：同样串口命令，或断网后连 `Gimbal-Config` 热点进 `http://192.168.4.1`。

## 8. 云函数本地测试

```bash
cd cloudbase
node tests/run.js              # 纯离线测试，不写数据
```
