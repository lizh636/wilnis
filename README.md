# 微边星域 · 室内环境智能巡检系统

> Wilnis — 一个用「多个独立小设备 + 声学桥 + 微信小程序」拼起来的室内环境巡检系统。
> 面向课程设计 / 毕业设计 / 演示场景，硬件成本低、断网也能本地闭环。
> 项目早期叫「威尔尼斯」（Wilnis），小程序与云函数代码里仍沿用这个旧名。

## 它由四个独立的「体」组成

| 体 | 硬件 | 职责 | 与本仓库的关系 |
|---|---|---|---|
| ① 感知板 | ESP32-S3（正点原子 ATK-DNESP32S3M，N16R8） | 采集火焰 / 积水 / 空气质量 / 烟雾 / 温湿度 / 人体存在，做本地判断、排风、声光报警，通过巴法云 MQTT 上报 | `firmware/`（基于 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 的 board 扩展） |
| ② 离线语音板 | CI-73T2（机芯智能，厂商固件，无源码） | 只能靠**声音**接收命令词：打开/关闭第 1~4 路继电器；无回执、无串口可达 | 本仓库**不含**厂商固件；只通过声学桥（播放预录唤醒词+命令词）驱动 |
| ③ 三轴云台 | ESP32-S3 + 3×42 步进 + DM542 | 摄像头俯仰/偏航；断网时自开热点 `Gimbal-Config` 本地控制 | `gimbal/` |
| ④ 摄像头 | 独立相机（USB/无线） | 画面采集，与上面三体无电气连接 | 不在本仓库（第三方相机） |

四体之间**只有声学/无线耦合**：感知板通过喇叭播「你好小宝 → 关闭第 3 路」，离线板听到后动作。
因此固件里所有「静默」操作对离线板都是无效的，必须真的把命令词播出去——这是本项目大量踩坑的来源，见 [docs/pitfalls.md](docs/pitfalls.md)。

## 功能

- **本地闭环**：火焰 → 4 ms 内断排风 + 开灭火继电器 + 声光报警；积水/空气差/烟雾各有对应策略，不依赖云端也不依赖电脑。
- **声学桥**：设备只播放板载预录 OGG，没有 TTS、没有网络音频流；声音既是提示也是控制信号。
- **微信小程序**（`miniprogram/`，uni-app / Vue 3 + 微信云开发）：实时看传感器、看报警记录、远程开排风/声光报警/一键全关、点演示场景、AI 指令输入。
- **云函数**（`cloudbase/`）：巴法云消息落库、设备上报鉴权、AI 分析单片机代码生成监控面板。
- **演示场景**：正常 / 空气差 / 积水 / 火焰 四个一键演示（12 秒一条，不用打火机/浇水也能跑完整链路）。

## 目录结构

```
firmware/     感知板固件（ESP-IDF v6.1，基于 xiaozhi-esp32 的 board 扩展）
gimbal/       云台 Arduino 固件（ESP32-S3 + 步进驱动）
miniprogram/  微信小程序（uni-app / Vue 3）
cloudbase/    微信云函数 + 离线测试
examples/     设备上报示例固件（ESP32 Arduino）
tools/        Mac/PC 侧辅助脚本（云台桥接、相机上传、照片服务）
docs/         架构、接线、常量、协议、快速开始、验证清单、踩坑记录
```

## 快速开始

1. **感知板**：装好 ESP-IDF v6.1 → 改 `firmware/main/boards/alientek/atk-dnesp32s3m-wifi/config.h` 里的
   `BEMFA_UID` / 主题名等配置 → 编译烧录两个 OTA 槽。详见 [docs/quickstart.md](docs/quickstart.md)、[firmware/README.md](firmware/README.md)。
2. **小程序**：用 HBuilderX 打开 `miniprogram/`，在 `manifest.json` 填自己的 appid，在 `utils/cloud.js` 填云环境 ID，
   编译到微信开发者工具。详见 [miniprogram/README.md](miniprogram/README.md)。
3. **云函数**：把 `cloudbase/cloudfunctions/*` 部署到微信云开发，配环境变量（巴法云 UID、大模型 Key 等）。
   详见 [cloudbase/README.md](cloudbase/README.md)。
5. **验证**：`./verify.sh`（离线自检，不需要云环境）。
4. **云台**：`gimbal/gimbal_wifi_v7.ino` 用 arduino-cli / Arduino IDE 编译烧录，详见 [gimbal/README.md](gimbal/README.md)。

## 配置与密钥（重要）

仓库里所有密钥都是**占位符**，必须自己填：

| 配置 | 位置 | 说明 |
|---|---|---|
| `BEMFA_UID` | `firmware/.../config.h`、`gimbal/*.ino` | 巴法云控制台的**用户私钥**，拿到就能控制你的设备，不要提交真实值 |
| `LLM_API_KEY` | 云函数环境变量 | 不要写进代码或仓库 |
| 云环境 ID / 小程序 appid | `miniprogram/utils/cloud.js`、`manifest.json`、`project.config.json` | 用你自己的 |
| WiFi | 设备运行时配网写入 NVS（不在源码里） | 详见 `docs/quickstart.md` |

公开部署前请读 [SECURITY.md](SECURITY.md) 与 [PUBLISHING.md](PUBLISHING.md)。

## 已知边界

- 本项目是课程/演示原型，不是量产产品：没有外壳防护、没做 EMC、强电部分需自行评估。
- **安全约束是硬编码的**：明火时禁止开排风（送氧助燃）、禁止关灭火继电器；修改逻辑时不要绕过。
- 离线语音板是厂商固件，命令词/唤醒词以厂商配置为准；本仓库只包含「怎么用声音驱动它」的部分。

## License

- 本仓库自有代码：**MIT**，见 [LICENSE](LICENSE)。
- `firmware/` 基于 xiaozhi-esp32（MIT），保留上游版权声明；第三方组件与素材见 [NOTICE.md](NOTICE.md)。
- 文档：CC BY 4.0（转载/引用请注明出处）。

## 团队成员

| 成员 | GitHub |
|---|---|
| 李子豪 | [@lizh636](https://github.com/lizh636) |
| 赵涵 | [@zhao-han-1](https://github.com/zhao-han-1) |
| 李晨鑫 | [@xiaoli-commits](https://github.com/xiaoli-commits) |

完整分工与版权说明见 [AUTHORS.md](AUTHORS.md)。

## 致谢

[xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)（语音交互框架与板级驱动）、Espressif ESP-IDF、
[esp32-sh1106-oled-emojis-web](https://github.com/yuxin06/esp32-sh1106-oled-emojis-web)（表情素材）、
uni-app / Vue 3、以及巴法云、微信云开发提供的免费额度。
