# 云开发部署说明

这个目录不是小程序本体，而是**部署云函数用的独立工程**（微信开发者工具要求云函数挂在某个项目下，而 uni-app 的 `unpackage/dist` 每次编译都会被重写，所以单独放一份）。

```
cloudbase/
  project.config.json     微信开发者工具的项目配置（cloudfunctionRoot 指向 cloudfunctions/）
  miniprogram/            空壳小程序，只为让工具能打开这个目录，不含业务代码
  cloudfunctions/
    system/               创建/删除系统、下发控制指令、确认告警、配置数据源（需要用户身份）
    device/               设备上报、设备拉取指令、上报告警（HTTP 访问服务）
    bemfa/                从巴法云拉取消息并写入云数据库（uid 只存在云函数环境变量里）
    analyzeCode/          代理大模型调用（Key 只存在云函数环境变量里）
```

## 一次性部署（约 15 分钟）

### 1. 开通云开发

微信开发者工具打开本项目后，点顶部「云开发」→ 开通 → 创建环境（例如 `prod-1a2b3c`）。
记下**环境 ID**，下一步要用。

### 2. 填环境 ID

打开 `utils/cloud.js`：

```js
export const CLOUD_ENV = 'prod-1a2b3c' // 你的环境 ID
export const DEVICE_ENDPOINT = ''      // 第 7 步再填
```

> 只有一个环境时 `CLOUD_ENV` 可以留空，会使用默认环境；但显式写死更稳妥，避免以后加了测试环境串数据。

### 3. 用微信开发者工具打开本目录

「导入项目」→ 选择 **本项目根目录下的 `cloudbase/`**（不是外层根目录）→ AppID 与小程序一致。
导入后左侧会出现 `cloudfunctions` 目录，这就是云函数的部署入口。

### 4. 建集合、权限、索引

云开发控制台 → 数据库 → 新建四个集合：

| 集合 | 用途 |
|---|---|
| `systems` | 系统信息、传感器/控制项定义、`access_key`、`last_report_at` |
| `sensor_data` | 每个传感器的最新读数，`_id` 固定为 `系统id__传感器key` |
| `control_log` | 控制指令流水，设备拉取后标记 `delivered` |
| `alerts` | 告警记录（跌倒、设备被碰倒、呼叫无响应），家属在小程序里确认 |

四个集合的权限都选 **「自定义安全规则」**，内容填：

```json
{
  "read": "doc._openid == auth.openid",
  "write": false
}
```

含义：用户只能读自己的数据，所有写入只能由云函数（管理员权限）完成。这样即使有人反编译小程序，也改不了别人的数据。

索引（数据库 → 索引管理）：

| 集合 | 索引字段 | 说明 |
|---|---|---|
| `systems` | `access_key`（唯一） | 设备上报时按 key 定位系统 |
| `systems` | `created_at`（降序） | 首页排序 |
| `sensor_data` | `system_id` + `updated_at`（降序） | 详情页按系统查、按时间排序 |
| `control_log` | `system_id` + `created_at`（降序） | 最近操作 |
| `control_log` | `system_id` + `delivered` | 设备拉取待执行指令 |
| `alerts` | `system_id` + `created_at`（降序） | 详情页告警列表 |
| `alerts` | `system_id` + `acked` | 判断是否还有未处理告警 |

### 5. 上传四个云函数

在微信开发者工具里，逐个右键 `cloudfunctions/system`、`device`、`bemfa`、`analyzeCode` →
**上传并部署：云端安装依赖**。

> 四个函数都依赖 `wx-server-sdk`，必须选「云端安装依赖」，不要选「所有文件」。

### 6. 配置 analyzeCode

云开发控制台 → 云函数 → `analyzeCode` → 配置：

- **超时时间：60 秒**（默认 3 秒肯定不够）
- 环境变量：

| 变量 | 示例 | 说明 |
|---|---|---|
| `LLM_BASE_URL` | `https://api.deepseek.com/v1` | OpenAI 兼容的接口根地址 |
| `LLM_API_KEY` | `sk-...` | 你的模型 Key，不要写进小程序代码 |
| `LLM_MODEL` | `deepseek-chat` | 响应快的模型更稳 |
| `LLM_MAX_TOKENS` | `1500` | 可选 |
| `LLM_TIMEOUT_MS` | `45000` | 可选 |

常见厂商填法：

```bash
# DeepSeek
LLM_BASE_URL=https://api.deepseek.com/v1  LLM_MODEL=deepseek-chat

# 阿里通义（DashScope OpenAI 兼容模式）
LLM_BASE_URL=https://dashscope.aliyuncs.com/compatible-mode/v1  LLM_MODEL=qwen-turbo

# 智谱
LLM_BASE_URL=https://open.bigmodel.cn/api/paas/v4  LLM_MODEL=glm-4-flash
```

### 6.5 配置 bemfa（巴法云数据源，可选）

如果设备的数据先发到巴法云、再由云函数拉取，就要配这个函数：

云开发控制台 → 云函数 → `bemfa` → 配置：

- **超时时间：20 秒**
- 环境变量 `BEMFA_UID`：巴法云控制台的**用户私钥**

> `BEMFA_UID` 等于你巴法云账号的私钥，只能放在云函数环境变量里，绝不能写进小程序代码或截图外传。

> **巴法云单条消息上限 128 字节**（HTTP 和 TCP 都是，超了返回 `10002`/`res=0`）。多传感器请用短 key：
>
> | 短 key | 映射到 |
> |---|---|
> | `t` | `temperature` |
> | `h` | `humidity` |
> | `s` | `smoke` |
> | `f` | `flame` |
> | `w` | `water` |
> | `ps` | `power_state` |
> | `fs` | `fan_state` |
>
> 例：`{"t":25.6,"h":55,"s":120,"ps":true,"fs":100}` 约 46 字节。

设备发布到主题的消息支持两种格式：

```json
{"readings":[{"key":"temperature","value":25.6},{"key":"smoke","value":120}]}
{"temperature":25.6,"smoke":120}
```

也可以带告警：

```json
{"readings":[...],"alert":{"type":"smoke","level":"critical","message":"烟雾浓度超限"}}
```

然后在小程序详情页「数据源（巴法云）」里填主题（只允许字母和数字），保存即可。云函数会记住同步游标，只拉取新消息，不会重复写。

### 7. 给 device 配 HTTP 访问服务

云开发控制台 → 云函数 → `device` → **HTTP 访问服务 / HTTP 网关** → 添加路径 `/device`。

- 身份验证：**关闭**（硬件没有办法携带小程序的登录态，鉴权靠 `access_key`）
- 记下完整地址，填回 `utils/cloud.js`：

```js
export const DEVICE_ENDPOINT = 'https://prod-1a2b3c.service.tcloudbase.com/device'
```

> 新版网关的地址形如 `https://<env>.api.tcloudbasegateway.com/v1/functions/device`，两种都可以，完整填进来就行。前端和固件都基于这个地址拼 `?action=...`。

### 8. 重新编译小程序

HBuilderX → 运行 → 运行到小程序模拟器。首次会请求云函数 `system` 的 `whoami`，成功即表示环境打通。

## 数据库结构

**systems**

| 字段 | 说明 |
|---|---|
| `_id` | 主键，页面里当作 `id` |
| `_openid` | 所属用户（云函数写入，用于安全规则） |
| `name` / `description` / `chip` | 名称、描述、主控芯片 |
| `access_key` | `wk_` + 24 位随机十六进制，服务端 `crypto.randomBytes` 生成 |
| `sensors` | `[{ key, label, unit, type }]`，`type` 为 `number / boolean / string` |
| `controls` | `[{ key, label, type, max? }]`，`type` 为 `switch / slider / button` |
| `code_file_path` | 代码文件名（可选） |
| `created_at` | 创建时间（云函数 `serverDate`） |
| `last_report_at` | 设备最后一次上报时间，首页在线状态只看这个字段 |

**sensor_data**：`_id = 系统id + '__' + key`（天然唯一），字段 `system_id / key / value / unit / online / updated_at`。

**control_log**：`system_id / control_key / command`（JSON 字符串）/ `delivered` / `created_at / delivered_at`。

## 设备协议

所有请求都打在 `DEVICE_ENDPOINT` 上，用 `action` 区分；鉴权只认 `access_key`。

### 上报

```http
POST {DEVICE_ENDPOINT}?action=report
Content-Type: application/json

{
  "key": "wk_xxxxxxxx",
  "readings": [
    { "key": "temperature", "value": 25.6 },
    { "key": "light", "value": 320 }
  ]
}
```

成功返回：

```json
{ "ok": true, "accepted": 2, "unknown": [], "at": 1730000000000 }
```

- `readings[].key` 必须是该系统里已定义的传感器 `key`，不认识的会出现在 `unknown` 里被忽略；
- 同一次上报里重复的 key 只取第一条；
- 单次最多 50 条，`value` 支持数字 / 布尔 / 字符串（≤200 字符）。

### 拉取指令

```http
GET {DEVICE_ENDPOINT}?action=commands&key=wk_xxxxxxxx
```

```json
{
  "ok": true,
  "commands": [
    { "id": "xxx", "control_key": "fan", "type": "slider", "value": 50, "created_at": "..." }
  ]
}
```

- 返回即标记为已下发（`delivered: true`），同一条指令不会重复返回；
- 建议设备每 5 秒轮询一次；示例见 `测试样例/greenhouse_esp32.ino`。

### 上报告警

设备确认异常后主动上报（AI 板调用）：

```http
POST {DEVICE_ENDPOINT}?action=alert
Content-Type: application/json

{
  "key": "wk_xxxxxxxx",
  "type": "fall",
  "level": "critical",
  "message": "检测到人员跌倒",
  "posture": "fallen"
}
```

| 字段 | 说明 |
|---|---|
| `type` | `fall`（确认摔倒）/ `tilt`（设备被碰倒待确认）/ `no_response`（呼叫无响应）/ `info` |
| `level` | 可选，`info / warn / critical`；不填按类型给默认值（fall、no_response 为 critical，tilt 为 warn） |
| `message` | 可选，最多 120 字；不填用默认文案 |
| `posture` | 可选，上报时的人体姿态，便于家属判断 |

返回 `{"ok":true,"id":"..."}`。云函数会同时更新 `systems` 上的 `last_alert_*` 字段，首页据此显示红色提醒；家属在小程序里点「确认」会调用 `system` 的 `ackAlert`。

### 控制下行（小程序 → 设备）

小程序点控制时：

1. `system` 函数写一条 `control_log`（本地留痕）；
2. `bemfa` 函数把指令发到 **`${数据主题}cmd`**；
3. 设备订阅 `${数据主题}` 和 `${数据主题}cmd`，收到命令执行。

指令格式：

```json
{"cmd":"fan","type":"switch","value":true}
```

- `alarm` 控制单独走 `${数据主题}alarm`（**MQTT 类型 1**），给 ESP32 固件的 MQTT 客户端订阅；其他控制仍走 `${数据主题}cmd`（按系统主题类型）；
- 命令主题还没建过时，云函数会自动创建（巴法云 v1 `createTopic`）；
- 数据主题和命令主题分开，**控制指令不会覆盖传感器最新值**；
- 断网时设备按本地规则执行（离线兜底），恢复后继续收指令；
- 用 TCP 主题时，`/set` 后缀不可用，必须用独立 `${topic}cmd`（已实测）。

## 验证

分三层，前两层有脚本，第三层必须在云环境里点。

### 第 1 层：离线自检（不需要云环境）

在项目根目录执行：

```bash
./verify.sh
```

覆盖 73 项检查：

- **云函数逻辑**（内存数据库 + 本地假模型服务）：创建校验、权限隔离、级联删除、上报 upsert、未知传感器过滤、指令下发与去重、模型请求构造、模型 401 错误转换、缺 Key 提示；
- **客户端纯函数**：Date / 毫秒字符串时间解析、模型输出提取与归一化、key 去重、H5 环境拦截。

> 它只证明「代码逻辑是对的」，不证明云环境配好了。

### 第 2 层：接口冒烟（部署完云函数再跑）

```bash
./verify.sh --endpoint https://<你的环境>.service.tcloudbase.com/device --key <详情页的 access_key>
```

检查 5 件事：HTTP 访问服务有没有绑对、`device` 函数有没有跑起来、`OPTIONS` 是否 204、无效密钥是否 401、真实密钥能否拉到指令。**这一步不写任何数据**。

### 第 3 层：小程序内验收

| # | 操作 | 预期结果 |
|---|---|---|
| 1 | 打开小程序 | 首页不出现红字；没有系统时显示「还没有单片机系统」 |
| 2 | 点右上角 ＋，粘贴代码，开始分析 | 10~30 秒后进入「确认信息」，名称/传感器/控制项不是空的 |
| 3 | 确认添加 | 回到首页出现卡片，状态为「无数据」 |
| 4 | 进详情，展开「设备接入」 | 能看到接入密钥和上报地址，地址不是「尚未配置」 |
| 5 | 用 curl 上报一条读数 | 详情页 5 秒内出现数值，小圆点变绿 |
| 6 | 拨一次开关 | toast「已下发」，「最近操作」多一条 |
| 7 | 用 curl 拉取指令 | 能取到刚才那条；再拉一次为空（已标记下发） |
| 8 | 返回首页 → 删除系统 | 卡片变「在线」，删除后从列表消失 |
| 9 | 用旧 `access_key` 再上报 | 返回 401 |

第 5、7 步的 curl：

```bash
# 上报
curl -X POST "https://<你的地址>/device?action=report" \
  -H "Content-Type: application/json" \
  -d '{"key":"wk_xxx","readings":[{"key":"temperature","value":25.6}]}'

# 拉指令
curl "https://<你的地址>/device?action=commands&key=wk_xxx"
```

### 额外：确认客户端确实写不进数据库

在微信开发者工具的调试器 Console 里执行：

```js
wx.cloud.database().collection('systems').add({ data: { name: 'hack' } })
```

应当报权限错误。如果添加成功，说明集合的安全规则没设成 `write: false`，需要回到第 4 步。

### 三层都覆盖不到的

- **云函数真实耗时**：本地假模型是瞬间返回的，分析慢不慢要真机点一次才知道；
- **配额与并发**：需要压测，MVP 阶段可以不做；
- **固件本身**：`测试样例/greenhouse_esp32.ino` 要按你的引脚、WiFi 和地址编译烧录，我无法在这里编译。

## 常见问题

| 报错 | 原因 | 处理 |
|---|---|---|
| `CLOUD_MISSING` | 没开通云开发，或跑在 H5 | 微信开发者工具里打开；公众平台开通云开发 |
| `FUNCTION_MISSING` | 云函数没上传 | 回到第 5 步 |
| `ENV_INVALID` | 环境 ID 写错 | 核对 `utils/cloud.js` 的 `CLOUD_ENV` |
| 添加系统失败：`没有权限操作这个系统` | 老数据缺 `_openid`，或换过环境 | 删除重建；确认环境 ID 没串 |
| 分析失败：`模型接口返回 401` | Key 错或没配 | 检查 `LLM_API_KEY` |
| 分析失败：`分析超时` | 模型太慢 / 代码太长 | 换 `qwen-turbo`、`glm-4-flash` 这类快模型；云函数超时调到 60 秒 |
| 设备上报 401 | `access_key` 不对 | 从详情页「复制密钥」重新粘 |
| 设备上报 404 | HTTP 访问服务没绑或路径不对 | 回到第 7 步，注意 `DEVICE_ENDPOINT` 要完整 |
| 控制台「云端测试」返回 `NO_IDENTITY` | 控制台测试不带小程序身份 | 正常现象。这两个函数要在小程序里、或用开发者工具的「云函数本地调试」测 |

## 费用与限制

### 先用免费环境，不要直接买套餐

微信云开发从 2025-02-19 起提供**免费云环境**（活动到 2026-12-31）：

- 每个「没有云环境、或云环境注销超过 1 个月」的小程序账号可以创建 1 个；
- **小程序未发布上线期间不需要续费**；
- 配额和基础套餐一致：20 万次调用/月、2GB 容量、10 万 GBs 云函数资源、2GB 出流量、500 QPS；
- 一旦发布上线，免费期只到**上线后第 15 天**，之后要转付费（基础套餐 19.9 元/月，原价 39）；
- 免费环境不支持资源加购，超额会被限流。

创建环境时选免费体验即可，不要直接下单套餐。

### 额度的关键在设备频率

「调用次数」按**云函数调用**算，每次上报、每次拉指令各算一次：

| 设备频率 | 上报/月 | 拉指令/月 | 合计 | 20 万额度占用 |
|---|---|---|---|---|
| 10 秒 / 5 秒 | 25.9 万 | 51.8 万 | **77.8 万** | 389%（超额，付费约 +29 元/月） |
| 60 秒 / 60 秒（默认） | 4.3 万 | 4.3 万 | **8.6 万** | 43% |
| 5 分钟 / 5 分钟 | 0.86 万 | 0.86 万 | 1.7 万 | 9% |

示例固件已经把间隔改成 60 秒（`REPORT_INTERVAL_MS` / `COMMAND_POLL_MS`），一台设备用下来只占四成额度，还能再挂一两台。想要更实时再调小，但先按这张表算一遍。

### 其他限制

- 小程序端单次查询最多 20 条，`utils/api.js` 已自动翻页（上限 200 条）。
- 云函数单次最长 60 秒，客户端不建议直接调用长耗时逻辑——这也是 AI 分析只做「一次性返回」的原因。
- 大模型 Token 走的是你自己的厂商账号，不占云开发额度；但 `analyzeCode` 没有限频，上线前记得加。

## 安全提醒

- `access_key` 等同于设备写权限，详情页可复制，不要发到公开群或截图外传；泄露后在详情页删除系统重建即可作废。
- 模型 Key 只放在云函数环境变量，永远不要写进 `utils/` 或 `manifest.json`。
- 四个集合都用 `write: false` 的安全规则，所有写操作必须过云函数。
- `analyzeCode` **没有做频率限制**：用户每点一次分析就会消耗模型额度。正式上线前建议在函数里按 `OPENID` 加冷却（例如 30 秒内只允许一次）或每日额度，否则容易被刷。
