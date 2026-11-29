# 02 · 代码地图（文件 → 职责 → 关键符号）

> 改代码前先在这里定位。括号里是行号锚点（会随改动漂移，用符号名搜索更稳）。

---

## A. 感知板固件 · ESP32-S3

**根目录**：`firmware/main/boards/alientek/atk-dnesp32s3m-wifi/`

| 文件 | 行数 | 职责 |
|---|---|---|
| `atk_dnesp32s3m.cc` | ~2966 | **主逻辑全部在这里**（采集/判断/执行/声学桥/演示/MQTT/工具注册） |
| `config.h` | 383 | 所有引脚、阈值、开关、MQTT 主题 |
| `bemfa_alarm.h` | 195 | 巴法云 MQTT 客户端封装（发布/订阅/回调） |
| `relay_bridge.h` | 414 | 继电器串口桥（UART1，旧方案；现主要走声学桥） |
| `lora_bridge.h` | 494 | LoRa 透传（预留，本期不启用） |
| `lora_protocol.h` | 172 | LoRa 帧格式 |
| `vision_cam.cc/.h` | 568/155 | ESP32-S3-CAM 视觉（**已裁撤** `VISION_ENABLE 0`） |
| `CI73T_PROTOCOL.md` | — | 离线板串口协议说明 |

### `atk_dnesp32s3m.cc` 关键符号索引

**类与状态**
| 符号 | 行 | 说明 |
|---|---|---|
| `class atk_dnesp32s3m_wifi` | 66 | 主类，继承 `WifiBoard` |
| `relay_ch_state_[4]` | 101 | 四路继电器软件状态（1风扇 2灭火 3排水 4指示灯） |
| `carried_close_mask_` | 136 | 静默置关过、离线板可能还没关的通道位；收尾/兜底据此补发关闭语音 |
| `flame_detected_` / `water_high_` / `air_bad_` | ~97 | 三大异常标志（volatile，跨任务） |
| `fan_on_` / `alarm_on_` | ~155/156 | 排风、声光当前状态 |
| `demo_mode_` / `demo_seq_` | 129/132 | 演示场景与防连点序号 |

**初始化**
| 函数 | 行 | 说明 |
|---|---|---|
| `InitializeSh1106Display()` | 178 | `DISPLAY_ENABLE 0` 时直接返回（屏幕已裁） |
| `InitializeAmpPower()` / `AmpPowerOn/Off()` | 203/224/237 | 功放 GPIO3 上下电（省电 + 防爆音） |
| `InitializeVision()` | 312 | 视觉初始化（VISION_ENABLE 0 时跳过） |
| `InitializeRelayBridge()` | 521 | 继电器串口（`RELAY_UART_ENABLE`） |
| `InitializeSensors()` | 2524 | 汇总所有传感器初始化 |
| `InitializeDht11()` / `Dht11Read()` | 2233 / 2244 | 温湿度 |
| `InitializeRadarUart()` / `HandleRadarLine()` | 2332 / 2349 | LD2410 人体雷达（UART0） |
| `InitializeWaterAdc()` | 2409 | 水位 ADC |
| `InitializeFan()` | 2591 | 排风 GPIO47 |

**执行器（改这里改行为）**
| 函数 | 行 | 说明 |
|---|---|---|
| `SetFan(bool on, bool manual)` | 2580 | 排风；`manual` 会写 `manual_fan_until_ms_` 锁定期 |
| `SetAlarm(bool on, bool with_lamp=true)` | 2507 | 声光（GPIO38）；`with_lamp=true` 时联动 CH4 指示灯并播报。**演示场景 3/4（积水/火焰）传 false**：只响蜂鸣器，不喊第四路 |
| `RelaySet(int ch, bool on, bool silent)` | 821 | **四路继电器唯一入口**；CH1~CH3 会播声学指令 |
| `SayRelayCommand(ch, on)` | 600 | 播「你好小宝 → 打开/关闭第X路」；语音忙时 2.5 秒 ×3 重试，刚播过同一命令会跳过 |
| `SpeakAcousticPair(clip, label)` | 674 | 通用声学桥播放器（唤醒词 → 3.3 秒 → 命令词）；等待期间状态被改会**补播当前状态的命令词**，不再只喊半句 |
| `SayAllClose()` | 735 | 一键全关（播「全部关闭」）；四路不是全关时整条跳过，不播半句 |
| `VoiceCloseChannels(mask)` | 789 | 串行补发若干路「关闭第X路」，避开唯一语音通道冲突（收尾/兜底用） |
| `TriggerAlarm(source, ms)` | 1881 | 触发报警（带保持期） |

**判断与上报**
| 函数 | 行 | 说明 |
|---|---|---|
| `ReadAirLevel()` | 2425 | 空气质量 → 0~100 指数 |
| `ReadWaterLevel()` | 2449 | 水位 → 0~100% |
| `ReadSmokeLevel()` | 2285 | 烟雾 → 0~100 |
| `PublishSensorState()` | 2058 | 组 JSON 发 MQTT |
| `SensorTask`（静态任务） | 1778 | **主循环状态机：火焰/积水/空气判断 + 自动排风** |

**演示与语音**
| 函数 | 行 | 说明 |
|---|---|---|
| `PlayDemoScene(int scene)` | 1938 | 1正常 2空气差 3积水 4火焰 5烟雾（窗口 12 秒）。**2026-11-27 拍板 s5 不上台**：小程序按钮已隐藏，代码保留 |
| `PlayAllPreRecorded()` | 2016 | 连播 6 段状态语音（含烟雾段，界面「全部播一遍」仍在） |
| `PlayStatusVoiceDeferred(clip)` | 578 | 状态语音（带去重 20 秒 + 语音仲裁） |
| `VoiceReserve(ms)` | 554 | 语音通道抢占 |
| `DemoAlarmAfterVoice`（任务） | 1920 | 语音播完 6 秒后才响警报 |

**远程控制（MQTT 指令分发）**
| 位置 | 说明 |
|---|---|
| `InstallNetworkAnnouncementWrapper()` 1191 | 注册 MQTT 回调 |
| 1216 起 `auto_voice` | 播预录语音 / `all` 全部播 / `s1~s5` 演示 |
| 1240 起 `relay_all` | 一键全关（**必须排在 `relayN` 之前匹配**；明火时保留 CH2 灭火） |
| 1260 起 `relay` / `relayN` | 单路控制（明火时拒绝开 CH1 / 关 CH2） |
| `bemfa_alarm_.Start(...)` 1274 | `fan`（明火拒绝开）/ `alarm` / `soundtest` |

**注册给 AI 的工具（MCP）**
| 函数 | 行 | 说明 |
|---|---|---|
| `RegisterRelayTools()` | 878 | relay1~4 |
| `RegisterLoraTools()` | 1078 | LoRa 相关 |
| `RegisterFanTools()` | 2602 | fan |
| `RegisterSensorTools()` | 2623 | 读传感器 |
| `RegisterVisionCheckTool()` | 499 | 视觉自检 |
| `StartSoundSelfTest()` | 2478 | 声光自检 |

---

## B. 云台固件 · Arduino

**文件**：`云台WiFi固件/gimbal_wifi_v7/gimbal_wifi_v7.ino`（~1090 行，单文件）

| 区块 | 行 | 内容 |
|---|---|---|
| 头部注释 | 1~34 | 接线、串口命令速查 |
| `struct Axis` / `ax[3]` | 38~57 | 三轴：4/5（偏航，80步/度）、17/18（俯仰左，71.11）、10/11（俯仰右，71.11） |
| `tiltGain = 1.9952` | 62 | 摄像头角 / 电机角 |
| 软限位 | 72~75 | `YAW ±80`（实际不限）、`PITCH ±90`、`PAN ±90` |
| `onTick()` | 116 | 40 kHz 步进中断 |
| `startSteps()` | 152 | 起步（**内含位置结算保护**） |
| `update()` | 160 | 加减速 |
| `abortMove()` | 176 | 中止并结算已走步数 |
| `settleAxis()` | 198 | 把 pending 并入 pos（防漂移） |
| `axisNowDeg()` / `pitchDeg()` / `panDeg()` | 210~232 | 角度换算（差动） |
| `moveAxisDeg()` / `moveMix()` / `movePitchDeg()` / `movePanDeg()` | 235~288 | 运动指令 |
| `jogStart()` / `stopJog()` | 290~310 | 点动 |
| `limitHit()` | ~300 | 限位判断（留 2° 余量） |
| `savePos()` / `loadPos()` | 340 / 331 | 位置持久化（NVS `pos`） |
| `savePosBeforeRestart()` | 335 | **重启前存位置**（修复"下线后限位变"的 bug） |
| `loadPreset()` / `savePreset()` | 315 / 348 | 视角预设（NVS `cfg`） |
| `gimbalCommand()` | 360 | 统一指令入口：left/right/up/down/stop/center/save/back/zero |
| WiFi 列表 | 404~457 | NVS `wifi`，最多 5 个，记住 last |
| `startAp()` / `stopAp()` | 460/472 | 热点 Gimbal-Config |
| `loopNetwork()` | 480 | WiFi 状态机 + 自愈 + MQTT 重连 |
| `statusJson()` | 560 | `/status` 返回 |
| `handleRoot()` | 576 | 网页 UI |
| `handleCmd()` / `handleMove()` / `handleStep()` | 640/655/690 | 控制接口 |
| `handleForceAp()` / `handleReboot()` / `handleForget()` | 703/720/731 | 运维接口 |
| `onMqtt()` | 743 | 解析 `{"value":"up"}`（**兼容空格**） |
| 串口命令 | 760~940 | m/r/y/v/g/k/p/s/z/save/back/wifi/ap/rb |
| `setup()` / `loop()` | 947 / 1002 | 主流程 |

**HTTP 接口**：`/` `/status` `/save` `/cmd?c=` `/move?y=&v=&p=` `/step?i=&d=` `/forget?k=1` `/reboot?k=1` `/ap?k=1`

---

## C. 小程序 · uni-app（Vue2）

| 文件 | 行数 | 职责 |
|---|---|---|
| `pages/index/index.vue` | 606 | 首页：系统列表、新建、共享入口 |
| `pages/detail/detail.vue` | 2310 | **详情页（功能最多）**：概览/音量/云台入口/传感器/告警/趋势/设备直控（含应急全关）/AI 指令/现场语音/更多操作 |
| `pages/observe/observe.vue` | 221 | 云台控制页：方向盘、记住/回到视角 |
| `pages/add/add.vue` | 836 | 新建系统 / 配网引导 |
| `pages/share/share.vue` | 398 | 分享控制页 |
| `utils/api.js` | 316 | 所有云函数调用封装（`listSystems`/`sendDeviceCommand`/`listAlerts`…） |
| `utils/cloud.js` | 75 | `wx.cloud.init`，`CLOUD_ENV` |
| `utils/analyzer.js` | 183 | 前端风险分析 |
| `utils/format.js` | 180 | 时间/数值格式化 |
| `utils/auth.js` | 66 | 登录态 |
| `App.vue` | 35 | 全局 |

**详情页关键方法（`detail.vue`）**
| 方法 | 说明 |
|---|---|
| `sendDeviceCommand(systemId, key, value)` | 走云函数 `bemfa` → MQTT |
| `deviceCmd(key, value, label)` | 带 UI 反馈的封装 |
| `oneKeyStop()` | **应急全关**：fan off + alarm off + `relay_all` |
| `sendAiCommand()` | AI 指令：本地规则优先，兜底 DeepSeek |
| `playScene(n)` | 演示场景 1~5 → 发 `auto_voice 's'+n` |
| `playAllVoices()` | 发 `auto_voice 'all'` |
| `ackAlert(id)` | 告警逐条确认 |

---

## D. 云函数 · 微信开发者工具

| 目录 | 行数 | 职责 |
|---|---|---|
| `cloudbase/cloudfunctions/bemfa/index.js` | 1017 | **巴法云桥**：同步数据、下发命令、告警入库、AI 问答 |
| `cloudbase/cloudfunctions/device/` | — | 设备上报入口（HTTP 访问服务） |
| `cloudbase/cloudfunctions/system/` | — | 系统/分享 CRUD |
| `cloudbase/cloudfunctions/analyzeCode/` | — | 分析工具 |

**`bemfa/index.js` 关键位置**
| 符号 | 行 | 说明 |
|---|---|---|
| `DEVICE_COMMANDS` | 873 | **命令白名单**（新增命令必须加这里） |
| `sendDeviceCommand(system, event)` | ~894 | 校验白名单 → 组 MQTT 消息 |
| `action === 'command'` | 943 | 下发控制 |
| `action === 'deviceCommand'` | 961 | 小程序主用 |
| `action === 'sync'` | 985 | 从巴法云拉最新数据 |
| `action === 'camera'` | 979 | 相机源 |
| AI 问答 | ~1010 | DeepSeek，`LLM_API_KEY` 硬编码（**注意**） |

---

## E. 离线板 · CI-73T2（无源码）

离线板固件由厂商平台生成，**本仓库不包含**（避免分发厂商版权固件）。需要自己购买 CI-73T2 模组，
用厂商烧录包烧录，命令词/动作在厂商平台配置。

| 资源 | 说明 |
|---|---|
| 模组与烧录包 | 向机芯智能（ChipIntelli）获取 |
| 唤醒词 / 命令词 | 「你好小宝」+「打开第X路」「关闭第X路」「全部关闭」 |
| 与感知板的关系 | 只靠声音，无 UART/MQTT 数据链路，见 [acoustic-bridge.md](acoustic-bridge.md) |
