#!/bin/bash
# サーバーを動かす。Finderでダブルクリック、または ./start.command
# 止めるときは Control + C。実機なしで試すときは ./start.command --sim
cd "$(dirname "$0")/server" || exit 1
export PATH="$HOME/.bun/bin:/opt/homebrew/bin:/usr/local/bin:$PATH"
command -v bun >/dev/null 2>&1 || { echo "ERROR: bun が必要です: brew install oven-sh/bun/bun"; exit 2; }
if [ "$1" = "--sim" ]; then
  (sleep 2; exec bun sim.ts --all >/dev/null) &
  trap "kill $! 2>/dev/null" EXIT
  bun server.ts
else
  exec bun server.ts
fi
