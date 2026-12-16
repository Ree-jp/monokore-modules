#!/bin/bash
# マイコンへ ビルド + USB書き込み + Wi-Fi設定(したいときだけ)。Finderでダブルクリックできる。
#   ./flash.command nanoc6 [/dev/cu.xxxx]
cd "$(dirname "$0")/firmware" || exit 1

BOARD="$1"
if [ -z "$BOARD" ]; then
  echo "どのマイコンに書き込みますか？"
  PS3="番号: "
  select BOARD in nanoc6 atom-matrix sticks3 stickc-plus2 core2; do [ -n "$BOARD" ] && break; done
fi

PORT="$2"
if [ -z "$PORT" ]; then
  shopt -s nullglob
  PORTS=(/dev/cu.usbserial-* /dev/cu.wchusbserial* /dev/cu.usbmodem*)
  if [ ${#PORTS[@]} -eq 0 ]; then
    echo "ERROR: マイコンが見つかりません。データ通信できるUSBケーブルでつないでください。"
    echo "  NanoC6 / StickS3 で見つからないとき: NanoC6は本体のボタンを押しながらUSBをさすと書き込みモードになります。"
    exit 3
  elif [ ${#PORTS[@]} -gt 1 ]; then
    echo "ERROR: 複数つながっています。1台だけにするか、ポートを指定してください: ./flash.command $BOARD /dev/cu.xxxx"
    printf '  %s\n' "${PORTS[@]}"
    exit 4
  fi
  PORT="${PORTS[0]}"
fi

echo "$BOARD を $PORT に書き込みます"
./pio run -e "$BOARD" -t upload --upload-port "$PORT" || { echo "書き込みに失敗しました"; exit 1; }

echo
read -r -p "続けてUSBでWi-Fiを設定しますか？（スマホのBluetoothでもできます）[y/N] " YN
[ "$YN" = "y" ] && .venv/bin/python tools/wifi.py "$PORT"
