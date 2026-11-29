# 发布到 GitHub 前的检查清单（PUBLISHING）

> 这个目录已经做过一轮脱敏，但**凭据轮换必须你本人在各平台完成**。

## 1. 轮换已经泄露过的凭据

- [ ] **巴法云**：控制台重置一次用户私钥（旧固件/旧 hex 里的 UID 立即失效），把新 UID 填进
      `firmware/main/boards/alientek/atk-dnesp32s3m-wifi/config.h` 和 `gimbal/*.ino`，重新烧录。
- [ ] **大模型**：DeepSeek 控制台删除旧 Key，新建一个只放云函数环境变量 `LLM_API_KEY`。
- [ ] 如果之前把含密钥的 zip/bin 发给过别人：当作已泄露处理，直接轮换。

## 2. 账号资源改成占位符

- [ ] `miniprogram/manifest.json`、`project.config.json` 的 appid 填你自己的（当前是空字符串）。
- [ ] `miniprogram/utils/cloud.js` 的 `CLOUD_ENV` 填你的云环境 ID（当前为空 = 默认环境）。
- [ ] `firmware/.../config.h` 的 `BEMFA_UID`、主题名（示例是 `labsensor004*`）改成你的。
- [ ] 云函数环境变量在云开发控制台配置，不要写进仓库。

## 3. 仓库里不应出现的东西（已排除，新增内容时注意）

- 任何 `*.bin` / `*.zip` / `build/` / `managed_components/` / `node_modules/` / `unpackage/`；
- 厂商 PDF、厂商固件、烧录工具包（离线板 CI-73T2、正点原子资料等）；
- 个人材料：设计文档、讲稿、答辩卡、结课报告、带姓名的截图；
- 真实设备 MAC / IP / WiFi 名称 / 现场照片；
- 历史记录：**不要**把旧目录直接 `git add .` 后再删文件——历史里仍能翻出来。

## 4. 首次推送

```bash
cd wilnis-opensource
git init -b main
git add .
git commit -m "Initial open-source release"
git remote add origin git@github.com:<你的账号>/<仓库名>.git
git push -u origin main
```

推送前最后跑一遍泄露扫描：

```bash
grep -rInE "2ec3a943|sk-[A-Za-z0-9]{20,}|BEMFA_UID\s*=\s*\"[0-9a-f]{32}\"" . || echo "clean"
```

## 5. 发布后

- [ ] 在仓库 About 里填简介、Topics（esp32s3, uni-app, wechat-miniprogram, iot, mqtt）；
- [ ] GitHub Releases 里附硬件接线图与演示视频（可选，注意别带个人信息）；
- [ ] 保留 NOTICE / LICENSE / 上游版权声明。

## 6. 本仓库已通过的验证（2026-11-29）

- **固件**：从干净 clone（无 `managed_components`、无 `build/`）用 ESP-IDF **v6.1** 完整编译通过，
  产物 `xiaozhi.bin` 约 2.5 MB；首次编译会自动下载约 700 MB 组件。
- **小程序**：HBuilderX 5.34 编译 `mp-weixin` 通过（manifest 里 appid 为空也能本地编译）。
- **云函数**：`./verify.sh` 离线自检 **132 + 31 项全部通过**（内存数据库 + 本地假模型服务，不写真实数据）。
- **未验证**：云台 `gimbal_wifi_v7.ino`（需要 arduino-cli + ESP32 core 3.x）；云函数部署到真实云环境后的接口冒烟。
