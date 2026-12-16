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
user = input("ユーザーID（eduroamなど大学のWi-Fiだけ。ふつうのWi-FiならEnter）: ").strip()
ttls = bool(user) and input("認証方式は TTLS/PAP ですか？（わからなければEnter = PEAP）[y/N] ").strip().lower() == "y"
anon = input("匿名ID（大学から指定があるときだけ。なければEnter）: ").strip() if user else ""
password = getpass.getpass("パスワード（画面には出ません）: ")
host = input("公開サーバーのURL（家のサーバーならEnter）: ").strip()
key = getpass.getpass("サーバーの合言葉（画面には出ません）: ").strip() if host else ""
name = input("モジュールの名前（変えないならEnter）: ").strip()

with serial.Serial(sys.argv[1], 115200, timeout=0.5) as port:
    time.sleep(4)  # つなぐと本体が起動し直すことがあるので待つ
    if name:
        send(port, {"c": "name", "name": name})
    command = {"c": "wifi", "ssid": ssid, "pass": password, "host": host, "key": key}
    if user:
        command |= {"user": user, "anon": anon, "eap": "ttls" if ttls else "peap"}
    send(port, command)
    print("設定しました。つながるのを待っています…")
    end = time.time() + (60 if user else 20)
    while time.time() < end:
        line = port.readline().decode(errors="replace").strip()
        if line.startswith(("wifi: ", "server: ")):
            print(" ", line)
        if line.startswith("cert: "):
            cert = json.loads(line[6:])
            print("\nこの証明書を信頼しますか？ 大学の案内と同じサーバー名か確かめてください（パスワードはまだ送っていません）")
            for label, key_ in (("サーバー", "name"), ("発行元", "issuer"), ("期限", "until"), ("SHA-256", "sha")):
                print(f"  {label}: {cert[key_]}")
            if input("信頼する？ [y/N] ").strip().lower() != "y":
                sys.exit("信頼しませんでした。このWi-Fiにはつながりません")
            send(port, {"c": "trust", "sha": cert["sha"]})
            end = time.time() + 60
        if line == "wifi: rejected":
            sys.exit("ログインできませんでした。ユーザーID・パスワード・認証方式を確かめてください")
        if line.startswith("server: "):
            break
