# 第三方组件与素材说明（NOTICE）

本仓库自有代码以 MIT 发布（见 LICENSE）。以下内容来自第三方，按各自许可证使用：

| 组件 / 素材 | 许可证 | 位置 / 说明 |
|---|---|---|
| [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) | MIT，© 2025 Shenzhen Xinzhi Future Technology Co., Ltd. and Project Contributors | `firmware/` 整体基于该项目扩展；完整许可证见 `firmware/LICENSE` |
| ESP-IDF / ESP-SR / LVGL 等 | Apache-2.0 / 各自许可证 | 由 ESP-IDF 组件管理器在编译时拉取，未随本仓库分发 |
| [esp32-sh1106-oled-emojis-web](https://github.com/yuxin06/esp32-sh1106-oled-emojis-web) | MIT，© 2025 yuxin06 | `firmware/third_party_emotes/` |
| uni-app / Vue 3 | MIT | `miniprogram/` 依赖 |
| wx-server-sdk（微信云开发） | 腾讯云开发 SDK，随 npm 安装 | `cloudbase/cloudfunctions/*/package.json` |
| 预录 OGG 语音 | 由 Microsoft Edge TTS（晓晓等中文音色）生成 | `firmware/main/assets/locales/zh-CN/` 等；仅作为可替换的示例素材，商用请自行确认 TTS 服务条款 |
| CI-73T2 离线语音板固件 | **厂商版权，未包含** | 需自行向机芯智能获取模组与烧录包；本仓库只含声学桥驱动方式 |
| 硬件资料 / 厂商 PDF | **未包含** | 请向正点原子、机芯智能、海凌科等厂商索取 |

如果你要再分发本仓库，请保留本文件与 `firmware/LICENSE`、`firmware/third_party_emotes/*/LICENSE`。
