#!/bin/bash
# マイコンへ ビルド + USB書き込み + Wi-Fi設定(したいときだけ)。Finderでダブルクリックできる。
# つないだマイコンの種類は自動で見分ける。何台つないでいてもよい。
#   ./flash.command [nanoc6 /dev/cu.xxxx]   種類とポートを手で決めたいとき
cd "$(dirname "$0")/firmware" || exit 1
export PATH="$HOME/.local/bin:/opt/homebrew/bin:/usr/local/bin:$PATH"
./pio --version >/dev/null || exit 2
if [ ! -x .venv/bin/esptool ]; then
  echo "初回準備: マイコンを見分ける道具を入れています…"
  uv pip install -q --python .venv/bin/python "esptool==5.7.0" || exit 2
fi
exec .venv/bin/python tools/flash.py "$@"
