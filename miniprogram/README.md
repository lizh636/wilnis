# 威尔尼斯 · 单片机系统监控

> 本模块是「微边星域」室内环境智能巡检系统的微信小程序端（旧名「威尔尼斯」）。

微信小程序（uni-app / Vue 3）+ 微信云开发。上传或粘贴单片机代码，云函数调用大模型识别其中的传感器与可控执行器，生成监控面板；设备按 `access_key` 上报数据后，面板自动刷新。

> 早期版本接的是 WorkBuddy Cloud SDK，现已完全移除：登录、数据库、AI 分析都改为微信云开发（云数据库 + 云函数），不再依赖任何第三方 BaaS。部署步骤见 [cloudbase/README.md](../cloudbase/README.md)。

## 功能

| 页面 | 说明 |
|---|---|
| 首页 `pages/index` | 系统列表、在线状态、下拉刷新 |
| 添加 `pages/add` | 选择代码文件或直接粘贴，AI 分析后可在保存前修改 |
| 详情 `pages/detail` | 传感器实时数据（5 秒轮询）、看护状态（姿态/倾角）、告警记录与确认、控制面板、设备接入信息、最近操作、删除系统 |

## 目录结构

```
pages/            页面（index / detail / add）
utils/
  cloud.js        云开发初始化、环境 ID、设备上报地址
  auth.js         确认云环境可用（云开发身份是隐式的）
  api.js          数据访问：读云数据库，写走云函数
  analyzer.js     调云函数 analyzeCode，整理模型输出
  format.js       展示层工具（时间、数值、错误文案、在线判断）
../cloudbase/     云函数工程（单独导入微信开发者工具部署）
../examples/      设备上报示例（ESP32 Arduino）
  cloudfunctions/system      创建/删除系统、下发指令、确认告警、配置数据源
  cloudfunctions/device      设备上报、设备拉取指令（HTTP）
  cloudfunctions/bemfa       从巴法云拉取消息写入云数据库
  cloudfunctions/analyzeCode 代理大模型调用
  tests/                     离线测试（../verify.sh 调用）
  README.md                  部署步骤、数据结构、设备协议、验证方法
verify.sh         一键验证入口
../examples/      可直接用于分析演示的 ESP32 代码
```

## 数据集合

| 集合 | 关键字段 |
|---|---|
| `systems` | `name` / `description` / `chip` / `access_key` / `sensors` / `controls` / `code_file_path` / `created_at` / `last_report_at` |
| `sensor_data` | `system_id` / `key` / `value` / `unit` / `online` / `updated_at`，`_id` 为 `系统id__key` |
| `control_log` | `system_id` / `control_key` / `command`（JSON 字符串）/ `delivered` / `created_at` |
| `alerts` | `system_id` / `type` / `level` / `message` / `posture` / `acked` / `created_at` |

四个集合都用安全规则 `{"read": "doc._openid == auth.openid", "write": false}`：用户只能读自己的数据，所有写入必须经云函数。字段与索引的完整说明在 [cloudbase/README.md](../cloudbase/README.md)。

## 设备上报

有两条路，按你们的设备形态选：

**A. 设备直接 POST 云函数（HTTP 访问服务）**

地址来自云开发「HTTP 访问服务」，配置后填到 `utils/cloud.js` 的 `DEVICE_ENDPOINT`。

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

设备每 5 秒轮询一次指令：

```http
GET {DEVICE_ENDPOINT}?action=commands&key=wk_xxxxxxxx
```

完整协议、返回示例和设备固件见 [cloudbase/README.md](../cloudbase/README.md) 与 [examples/greenhouse_esp32.ino](../examples/greenhouse_esp32.ino)。

**B. 设备发巴法云，云函数拉取**

设备把 JSON 发到巴法云主题（MQTT/TCP），云函数 `bemfa` 用 `BEMFA_UID` 拉取最新消息、写入云数据库。巴法云单条消息上限 **128 字节**，多传感器用短 key（`t/h/s/f/w/ps/fs`，云函数自动映射回完整 key）。
小程序详情页「数据源（巴法云）」里填主题即可，`uid` 只存在云函数环境变量里。配置见 [cloudbase/README.md](../cloudbase/README.md#65-配置-bemfa巴法云数据源可选)。

控制下行：小程序点控制 → 云函数写 `control_log` → 发到 `${主题}cmd` → 设备订阅执行，命令主题不存在时自动创建。协议细节见 [cloudbase/README.md](../cloudbase/README.md)。

## 本地运行

1. 微信开发者工具打开本项目，开通云开发并创建环境；把环境 ID 填进 `utils/cloud.js` 的 `CLOUD_ENV`。
2. 按 [cloudbase/README.md](../cloudbase/README.md) 建集合、上传四个云函数、给 `device` 配 HTTP 访问服务。
3. HBuilderX → 运行 → 运行到小程序模拟器 → 微信开发者工具。
4. 小程序 AppID 已写入 `manifest.json` 的 `mp-weixin.appid`；不要把任何 Key 放进前端代码。

> 不需要配置服务器域名：云函数调用走微信内部通道。
> 只有设备侧访问 HTTP 访问服务，那是硬件在用，与小程序域名白名单无关。

## 验证

```bash
../verify.sh                                    # 离线自检，不需要云环境
../verify.sh --endpoint https://xxx/device      # 部署完云函数后的接口冒烟
../verify.sh --endpoint https://xxx/device --key wk_xxx   # 再验证真实密钥
```

`../verify.sh` 会自动找 node（PATH → HBuilderX 自带 → 本机运行时）。离线部分覆盖 73 项：云函数业务逻辑（创建校验、权限隔离、级联删除、上报 upsert、指令去重、模型请求构造）和客户端纯函数（时间解析、模型输出归一化、H5 拦截）。

三层的完整验收步骤（含真机与 curl 用例、失败对照表）见 [cloudbase/README.md](../cloudbase/README.md#验证)。

## 费用

云开发对**未发布上线**的小程序提供免费环境（2025-02-19 起，活动到 2026-12-31）：配额 20 万次调用/月，足够 1~2 台设备按 60 秒频率上报。发布上线后免费期只到第 15 天，之后基础套餐 19.9 元/月。

设备频率直接决定额度占用：10 秒上报 + 5 秒轮询约 78 万次/月（超额），60 秒则是 8.6 万次（四成）。示例固件默认已改成 60 秒，换算表见 [cloudbase/README.md](../cloudbase/README.md#费用与限制)。

## 运行目标的区别（重要）

| 运行方式 | 能做什么 | 不能做什么 |
|---|---|---|
| 运行到微信开发者工具 | 云开发数据库、微信身份、AI 分析、控制指令 | — |
| 运行到浏览器（H5） | 预览页面样式 | 没有 `wx.cloud`，读不到数据；首页会提示“当前是浏览器预览环境” |

H5 构建里 `window.wx` 只是 `uni` 的别名，没有 `getAccountInfoSync` 也没有 `cloud`，所以拿不到身份也连不上云开发，这不是配置问题。

## 常见报错

| 报错 | 原因 | 处理 |
|---|---|---|
| `CLOUD_MISSING` | 没开通云开发，或跑到了 H5 | 用微信开发者工具运行，并在公众平台开通云开发 |
| `FUNCTION_MISSING` | 云函数没上传 | 见 [cloudbase/README.md](../cloudbase/README.md) 第 5 步 |
| `ENV_INVALID` | `CLOUD_ENV` 写错 | 核对云开发控制台的环境 ID |
| 添加系统后列表为空 | 集合权限不是「仅创建者可读」或安全规则写错 | 按 cloudbase/README.md 第 4 步重配 |
| 详情页一直「暂无上报」 | 设备上报地址不对，或 `access_key` 不匹配 | 用 curl 按验证清单跑一遍 |
| 选择文件没反应 / `errno 112` | 公众平台没配置用户隐私保护指引 | 在「设置 → 服务内容声明 → 用户隐私保护指引」里声明“选中的文件”，然后重新选择 |
| 分析超时 | 模型太慢 | 换成 `qwen-turbo` / `glm-4-flash` 这类快模型，并把云函数超时设为 60 秒 |
| 点控制没反应 | 设备没有轮询 `?action=commands` | 参考示例固件补上轮询 |

## 维护提示

- 环境 ID、设备上报地址集中在 `utils/cloud.js`；
- **换 AppID 要改三处**：`manifest.json` → `mp-weixin.appid`、根目录 `project.config.json` → `appid`（HBuilderX 用它生成 dist 的配置）、`cloudbase/project.config.json` → `appid`；
- 模型 Key、模型名只在云函数 `analyzeCode` 的环境变量里，永远不要写进小程序代码；
- 云函数代码在 `cloudbase/cloudfunctions/`，改完要在微信开发者工具里重新上传；
- 前端改完要在 HBuilderX 重新编译；旧的 `unpackage/dist` 已删除（里面是 WorkBuddy 版本）；
- 提交前跑一次 `../verify.sh`，它能挡住大部分"改坏了"的情况；
- `node_modules/` 现在没有任何运行时依赖（`@dcloudio/uni-ui` 未被使用），可以整个删掉；
- 项目目前没有纳入 Git，改动前建议先 `git init` 留个基线。
