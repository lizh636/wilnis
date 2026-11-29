# 辅助脚本（tools/）

运行在电脑侧（Mac/PC）的调试与桥接脚本，**不影响设备独立运行**（项目设计目标是不依赖电脑）。

| 脚本 | 用途 |
|---|---|
| `gimbal_bridge.py` | 把小程序/巴法云的控制转发给云台（调试用） |
| `gimbal_bridge_handoff.py` | 交接版云台桥接 |
| `camera_upload.py` | 相机照片上传到对象存储/云开发 |
| `photo_server.py` | 本地照片浏览服务 |
| `start_*.sh` | 上述脚本的启动包装 |

统一用环境变量传密钥：

```bash
export BEMFA_UID=你的巴法云私钥
python3 tools/gimbal_bridge.py
```
