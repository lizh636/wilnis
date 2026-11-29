# 贡献指南

仓库地址：https://github.com/lizh636/wilnis

## 方式一：Fork + Pull Request（不需要协作者邀请）

这是最稳的方式，收不到邀请也能直接参与：

1. 打开 https://github.com/lizh636/wilnis ，点右上角 **Fork**，仓库会复制到你自己的账号下；
2. 克隆你的 fork 并开分支：
   ```bash
   git clone https://github.com/<你的用户名>/wilnis.git
   cd wilnis
   git checkout -b feature/your-change
   ```
3. 改完后提交、推送：
   ```bash
   git add -A
   git commit -m "你的改动说明"
   git push origin feature/your-change
   ```
4. 在你的 fork 页面点 **Contribute → Open pull request**，目标选 `lizh636/wilnis` 的 `main` 分支；
5. 维护者合并后，你的提交和头像会出现在仓库的 **Contributors** 里。

## 方式二：接受协作者邀请（有直接 push 权限）

- 邀请会出现在 GitHub 的 **通知**（https://github.com/notifications）和已注册邮箱里；
- 也可以直接打开 **https://github.com/lizh636/wilnis/invitations** 接受；
- 收不到邀请时依次检查：
  1. 登录的账号是否就是被邀请的账号（右上角头像确认用户名）；
  2. Settings → Emails 里主邮箱是否已 **Verified**（新注册账号必须先验证邮箱）；
  3. 垃圾邮件里搜发件人 `notifications@github.com`，主题含 `You've been invited to collaborate`；
  4. Settings → Notifications 里邮件通知是否被关闭；
  5. 邀请 **7 天**过期，过期请联系维护者重发。

## 提交身份说明

- 本仓库的提交统一署名为 `Wilnis Project <219658856+lizh636@users.noreply.github.com>`，
  关联到维护者 @lizh636 的 GitHub 账号，贡献记录不会错记到他人名下；
- **不要**使用 `xxx@users.noreply.github.com` 这种不带数字 ID 的旧式 noreply 邮箱——
  GitHub 会把它解析成同名账号（本仓库之前就因此把提交错误归给了一个陌生人 `wilnis`）；
- 从自己 fork 提交 PR 时，用自己账号配置的邮箱即可。

## 提交前自检

| 改动范围 | 命令 |
|---|---|
| 云函数 / 小程序客户端 | `./verify.sh` |
| 感知板固件 | `cd firmware && python3 scripts/build.py alientek/atk-dnesp32s3m-wifi --name atk-dnesp32s3m-wifi` |
| 文档 | 检查相对链接可点开即可 |

## 注意

- **不要提交任何密钥**（API Key、UID、云环境 ID、appid），细节见 [SECURITY.md](SECURITY.md)；
- 仓库结构见 [docs/README.md](docs/README.md)；
- 提交信息用中文、英文都可以，说清「改了什么、为什么」即可。
