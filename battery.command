#!/bin/bash
# StickS3 / Core2 から電池テストの記録を吸い出して logs/ に保存する。Finderでダブルクリックできる。
#   ./battery.command [/dev/cu.xxxx]
cd "$(dirname "$0")/firmware" || exit 1
export PATH="$HOME/.local/bin:/opt/homebrew/bin:/usr/local/bin:$PATH"
./pio --version >/dev/null || exit 2
exec .venv/bin/python tools/battery.py "$@"
