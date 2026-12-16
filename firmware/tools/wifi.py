"""USBでつないだモジュールにWi-Fiと名前を設定する。  .venv/bin/python tools/wifi.py /dev/cu.xxxx"""
import getpass
import json
import sys
import time

import serial  # PlatformIO と一緒に入っている


def send(port: serial.Serial, command: dict) -> None:
    port.reset_input_buffer()
    port.write((json.dumps(command, ensure_ascii=False) + "\n").encode())
    end = time.time() + 5
    while time.time() < end:
        line = port.readline().decode(errors="replace").strip()
        if line == "ok":
            return
        if line.startswith("error: "):
            sys.exit(line)
    sys.exit("返事がありません。USBをさし直して、もう一度ためしてください")


ssid = input("Wi-Fiの名前（2.4GHz）: ").strip()
password = getpass.getpass("パスワード（画面には出ません）: ")
host = input("公開サーバーのURL（家のサーバーならEnter）: ").strip()
key = getpass.getpass("サーバーの合言葉（画面には出ません）: ").strip() if host else ""
name = input("モジュールの名前（変えないならEnter）: ").strip()

with serial.Serial(sys.argv[1], 115200, timeout=0.5) as port:
    time.sleep(4)  # つなぐと本体が起動し直すことがあるので待つ
    if name:
        send(port, {"c": "name", "name": name})
    send(port, {"c": "wifi", "ssid": ssid, "pass": password, "host": host, "key": key})
    print("設定しました。つながるのを待っています…")
    end = time.time() + 20
    while time.time() < end:
        line = port.readline().decode(errors="replace").strip()
        if line.startswith(("wifi: ", "server: ")):
            print(" ", line)
        if line.startswith("server: "):
            break
