# 06 · 协议与接口

---

## 一、巴法云 MQTT

**地址**：`bemfa.com:9501`（TCP，非 TLS）
**UID**：`YOUR_BEMFA_UID`
**ClientID**：直接用 UID；订阅自己的主题

| 主题 | 方向 | 载荷示例 |
|---|---|---|
| `labsensor004ctrl` | 云/小程序 → 设备 | `{"cmd":"fan","value":"on"}` |
| `labsensor004data` | 设备 → 云 | `{"flame":false,"air_quality":false,"water_level":0,"air_level":0,"presence":true,"distance":52,"fan_on":false}` |
| `labsensor004env` | 设备 → 云 | `{"t":26,"h":33,"s":36,"a":0}` |
| `labsensor004event` | 设备 → 云 | `{"count":218,"source":"air"}` |
| `labsensor004alarm` | 设备 → 云 | `{"cmd":"alarm","value":false}` |

> **128 字节限制**：单条消息别超；传感器多了要拆主题。

### 设备接受的 `cmd`（感知板）

| cmd | value | 效果 |
|---|---|---|
| `fan` | `on`/`off` | 顶部排风（同时驱动 CH1 第二风扇） |
| `alarm` | `on`/`off` | 声光 + CH4 指示灯 |
| `relay1`~`relay4` | `on`/`off` | 单路继电器（CH1~CH3 播声学指令） |
| `relay_all` | `on` | 一键全关（播「全部关闭」） |
| `auto_voice` | `0`~`4` | 播状态语音（0应急 1空气 2高温 3待机 4正常） |
| `auto_voice` | `all` | 连播全部预录 |
| `auto_voice` | `s1`~`s5` | 演示场景 |
| `soundtest` | — | 声光自检 |
| `volume` | `0`~`100` | 音量 |

### 云台接受的 `value`（同 `labsensor004ctrl`）

`left` `right` `up` `down` `stopYaw` `stopPitch` `stop` `center` `save` `back` `zero`

> 云台和感知板**共用 ctrl 主题**，靠 `cmd` 字段区分：
> 云台只在 `msg` 含 `"value"` 时解析 value（它不看 cmd）。

---

## 二、离线板串口协议（AA 55 帧）

**物理**：UART 9600 8N1
**帧格式**：`AA 55 <msgno> 55 AA`

| 消息号 | 动作 |
|---|---|
| `A6` | CH1 开 |
| `A5` | CH1 关 |
| `A0` | CH2 开 |
| `C1` | CH2 关 |
| `A4` | CH3 开 |
| `C4` | CH3 关 |
| `C3` | CH4 开 |
| `B7` | CH4 关 |

> ⚠️ 以上是**旧固件**的映射。现在主要走**声学桥**（喊话），串口只是备用。
> 新固件的 msgno 由厂商平台导出文件决定（本仓库不含厂商固件与导出 JSON）。

**声学桥（主用）**：
```
感知板喇叭 →「你好小宝」→ 停 1.8 秒 →「打开第X路」→ 离线板继电器动作
```

---

## 三、云台 HTTP API

Base：`http://<云台IP>/`（当前 `<LAN_IP>`）

| 接口 | 参数 | 返回 |
|---|---|---|
| `GET /` | — | HTML 控制页 |
| `GET /status` | — | JSON：`ip/ssid/rssi/ap/mqtt/yaw/pitch/pan/a1/a2/a3/skew/kg/preset` |
| `GET /cmd?c=xxx` | `c`=方向/动作 | 文本：`ok <c> \| yaw=.. pitch=..`（含限位提示） |
| `GET /move?y=&v=&p=` | 偏航/俯仰/平移绝对角 | 文本 |
| `GET /step?i=&d=` | 轴号 1~3、相对角 | 文本（标定用） |
| `GET /save?ssid=&pass=` | 新增 WiFi | HTML（3 秒后跳回） |
| `GET /forget?k=1` | — | 清空 WiFi 并开热点 |
| `GET /reboot?k=1` | — | 保存位置后重启 |
| `GET /ap?k=1&hold=30` | 强制热点 N 秒 | 文本 |

**热点模式**：`Gimbal-Config`（无密码）→ `http://192.168.4.1`

---

## 四、微信云函数接口

**调用方式**：`wx.cloud.callFunction({ name: 'bemfa', data: {...} })`

| action | 参数 | 作用 |
|---|---|---|
| `command` | `systemId` `cmd` `value` | 通用下发 |
| `deviceCommand` | `systemId` `key` `value` | **小程序主用**（走白名单） |
| ~~`speak`~~ | ~~`systemId` `text`~~ | **已移除（2026-11-27）**：项目不依赖电脑，不做 TTS；固件收到也直接忽略 |
| `demo` | `systemId` | 播演示 |
| `sync` | `systemId` | 从巴法云拉最新数据 |
| `camera` | `systemId` | 相机源 |

**白名单**：`DEVICE_COMMANDS`（index.js:873）—— 新增命令必须加。

---

## 五、云数据库集合

| 集合 | 内容 |
|---|---|
| `systems` | 系统配置（bemfa_topic、相机源、分享码） |
| `sensor_data` | 传感器历史（趋势曲线数据源） |
| `alerts` | 告警记录（逐条确认） |
| `control_logs` | 控制操作日志 |
| `shares` | 分享码 |

---

## 六、小程序 ↔ 云函数调用链

```
detail.vue  oneKeyStop()
   ↓ sendDeviceCommand(systemId, 'relay_all', 'on')     utils/api.js:164
云函数 bemfa  action='deviceCommand'
   ↓ 校验 DEVICE_COMMANDS.relay_all ✓
   ↓ POST https://apis.bemfa.com/va/postJsonMsg
巴法云 labsensor004ctrl  {"cmd":"relay_all","value":"on"}
   ↓ MQTT
感知板  InstallNetworkAnnouncementWrapper 回调
   ↓ 匹配 relay_all
本地清四路 + SetFan(false) + SayAllClose()
   ↓ 声学桥
离线板听到「你好小宝」→「全部关闭」→ 四路断开
```

---

## 七、感知板 MCP 工具（AI 可调用）

板子通过 xiaozhi 的 MCP 暴露工具，AI/小程序可直接调：

| 工具 | 作用 |
|---|---|
| `relay1`~`relay4` | 单路（等同 MQTT relayN） |
| `fan` | 排风 |
| `sensor` / `read_sensor` | 读传感器 |
| `lora_*` | LoRa 相关（预留） |
| `vision_check` | 视觉自检（已裁） |

注册位置：`RegisterRelayTools()` / `RegisterFanTools()` / `RegisterSensorTools()`
