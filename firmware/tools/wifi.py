"""USBでつないだモジュールにWi-Fiと名前を設定する。何台でもまとめてできる。
  .venv/bin/python tools/wifi.py /dev/cu.xxxx [/dev/cu.yyyy …]"""
import getpass
import json
import sys
import time

import serial  # PlatformIO と一緒に入っている


class Failed(Exception):
    pass


def send(port: serial.Serial, command: dict) -> None:
    port.reset_input_buffer()
    port.write((json.dumps(command, ensure_ascii=False) + "\n").encode())
    end = time.time() + 5
    while time.time() < end:
        line = port.readline().decode(errors="replace").strip()
        if line == "ok":
            return
        if line.startswith("error: "):
            raise Failed(line)
    raise Failed("返事がありません。USBをさし直して、もう一度ためしてください")


def ask_settings() -> dict:
    """全部のモジュールに共通の設定をきく"""
    ssid = input("Wi-Fiの名前（2.4GHz）: ").strip()
    user = input("ユーザーID（eduroamなど大学のWi-Fiだけ。ふつうのWi-FiならEnter）: ").strip()
    ttls = bool(user) and input("認証方式は TTLS/PAP ですか？（わからなければEnter = PEAP）[y/N] ").strip().lower() == "y"
    anon = input("匿名ID（大学から指定があるときだけ。なければEnter）: ").strip() if user else ""
    password = getpass.getpass("パスワード（画面には出ません）: ")
    host = input("公開サーバーのURL（家のサーバーならEnter）: ").strip()
    key = getpass.getpass("サーバーの合言葉（画面には出ません）: ").strip() if host else ""
    command = {"c": "wifi", "ssid": ssid, "pass": password, "host": host, "key": key}
    if user:
        command |= {"user": user, "anon": anon, "eap": "ttls" if ttls else "peap"}
    return command


def confirm_cert(cert: dict, trusted: set[str]) -> None:
    if cert["sha"] in trusted:
        print("  さっき信頼したものと同じ証明書でした")
        return
    print("\nこの証明書を信頼しますか？ 大学の案内と同じサーバー名か確かめてください（パスワードはまだ送っていません）")
    for label, key in (("サーバー", "name"), ("発行元", "issuer"), ("期限", "until"), ("SHA-256", "sha")):
        print(f"  {label}: {cert[key]}")
    if input("信頼する？ [y/N] ").strip().lower() != "y":
        raise Failed("信頼しなかったので、このWi-Fiにはつながりません")
    trusted.add(cert["sha"])


def apply(path: str, command: dict, trusted: set[str]) -> None:
    """1台に設定して、サーバーにつながるまで見守る"""
    with serial.Serial(path, 115200, timeout=0.5) as port:
        time.sleep(4)  # つなぐと本体が起動し直すことがあるので待つ
        send(port, {"c": "identify"})
        name = input("いま光った（音が鳴った）モジュールの名前（変えないならEnter）: ").strip()
        if name:
            send(port, {"c": "name", "name": name})
        send(port, command)
        print("設定しました。つながるのを待っています…")
        wait = 60 if command.get("user") else 20
        end = time.time() + wait
        while time.time() < end:
            line = port.readline().decode(errors="replace").strip()
            if line.startswith(("wifi: ", "server: ")) and "dropped" not in line and "waiting" not in line:
                print(" ", line)
            if line.startswith("cert: "):
                cert = json.loads(line[6:])
                confirm_cert(cert, trusted)
                send(port, {"c": "trust", "sha": cert["sha"]})
                end = time.time() + wait
            if line == "wifi: rejected":
                raise Failed("ログインできませんでした。ユーザーID・パスワード・認証方式を確かめてください")
            if line.startswith("connected"):
                print("  サーバーまでつながりました！")
                return
    raise Failed("設定は保存しましたが、時間内にサーバーまでつながりませんでした。Wi-Fiの名前とパスワード、サーバーを確かめてください")


def setup(modules: list[tuple[str, str]]) -> bool:
    """modules は (ポート, 種類の名前)。1台うまくいかなくても残りは続ける"""
    if len(modules) > 1:
        print(f"\nWi-Fiとサーバーの設定は、{len(modules)}台で同じものを使います。名前は1台ずつききます。")
    command, trusted, good = ask_settings(), set(), True
    for path, label in modules:
        print(f"\n===== {label} ({path}) =====")
        try:
            apply(path, command, trusted)
        except (Failed, serial.SerialException) as e:
            print(f"× {e}")
            good = False
    return good


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    sys.exit(0 if setup([(p, "モジュール") for p in sys.argv[1:]]) else 1)
