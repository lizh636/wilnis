#!/usr/bin/env bash
# 威尔尼斯验证脚本
#
#   ./verify.sh                                    离线自检（不需要云环境）
#   ./verify.sh --endpoint https://xxx/device      额外做接口冒烟（部署后）
#   ./verify.sh --endpoint https://xxx/device --key wk_xxx
#
# 会自动找 node：PATH → HBuilderX 自带 → DSH 运行时。
set -u

DIR="$(cd "$(dirname "$0")" && pwd)"

NODE=""
if command -v node >/dev/null 2>&1; then
  NODE="$(command -v node)"
elif [ -x "/Applications/HBuilderX.app/Contents/HBuilderX/plugins/node/node" ]; then
  NODE="/Applications/HBuilderX.app/Contents/HBuilderX/plugins/node/node"
elif [ -x "$HOME/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/node/bin/node" ]; then
  NODE="$HOME/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/node/bin/node"
fi

if [ -z "$NODE" ]; then
  echo "找不到 node。任选一种："
  echo "  1) 安装 Node.js: https://nodejs.org/"
  echo "  2) 直接用 HBuilderX 自带的："
  echo "     /Applications/HBuilderX.app/Contents/HBuilderX/plugins/node/node \"$DIR/cloudbase/tests/run.js\""
  exit 1
fi

echo "使用 node: $NODE ($("$NODE" --version))"
exec "$NODE" "$DIR/cloudbase/tests/run.js" "$@"
