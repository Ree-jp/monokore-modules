"""USBでつないだ StickS3 / Core2 から電池テストの記録を吸い出し、logs/ に CSV で保存する。

ふつうは battery.command から使う。
    ./battery.command                 つないでいる全部から
    ./battery.command /dev/cu.xxxx    ポートを決めて
"""
import sys
import time
from datetime import datetime
from pathlib import Path

import serial  # PlatformIO と一緒に入っている
from serial.tools import list_ports

ROOT = Path(__file__).resolve().parents[2]  # modules/


def ports() -> list[str]:
    if len(sys.argv) > 1:
        return sys.argv[1:]
    return sorted(p.device for p in list_ports.comports() if "usbmodem" in p.device or "usbserial" in p.device)


def block(lines: list[str], name: str) -> list[str] | None:
    try:
        i = lines.index(f"---BEGIN {name}---")
        return lines[i + 1 : lines.index(f"---END {name}---", i)]
    except ValueError:
        return None


def ask(port: str) -> str:
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 0.5
    s.dtr = s.rts = False  # Core2 などは DTR/RTS で再起動してしまうので触らない
    s.open()
    buf = b""
    try:
        for _ in range(3):  # 開いたときに再起動しても、起動を待って送り直す
            time.sleep(1.5)
            s.reset_input_buffer()
            s.write(b"\nbattery dump\n")
            buf = b""
            deadline = time.time() + 15
            while b"---END RESULTS---" not in buf and time.time() < deadline:
                buf += s.read(4096)
            if b"---END RESULTS---" in buf:
                break
    finally:
        s.close()
    return buf.decode(errors="replace").replace("\r", "")


def save(port: str) -> None:
    lines = ask(port).split("\n")
    device = next((l.split()[1:] for l in lines if l.startswith("---DEVICE---")), None)
    log, res = block(lines, "LOG"), block(lines, "RESULTS")
    if not device or log is None or res is None:
        print(f"{port}: 記録を受け取れませんでした (電池テスト入りのファームの StickS3 / Core2 ではない?)")
        return
    dev_id, board = (device + ["?", "?"])[:2]
    out = ROOT / "logs"
    out.mkdir(exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    (out / f"battery-{board}-{dev_id}-{stamp}.csv").write_text("\n".join(log) + "\n")
    (out / f"battery-results-{board}-{dev_id}-{stamp}.csv").write_text("\n".join(res) + "\n")
    print(f"{board} {dev_id} ({port})")
    print(f"  保存: logs/battery-{board}-{dev_id}-{stamp}.csv ({max(len(log) - 1, 0)} 行)")
    rows = [r for r in res[1:] if r]
    if not rows:
        print("  まだ結果はありません")
    for row in rows:
        run, sec, smv, emv, spct, epct, reason = row.split(",")
        sec = int(sec)
        label = {"empty": "電池切れ", "usb": "USBで中断"}.get(reason, reason)
        print(f"  #{run}: {sec // 3600}時間{sec // 60 % 60:02d}分  "
              f"{int(smv) / 1000:.2f}V→{int(emv) / 1000:.2f}V  {label}")


def main() -> None:
    found = ports()
    if not found:
        sys.exit("USBでつないだマイコンが見つかりません")
    for p in found:
        try:
            save(p)
        except serial.SerialException as e:
            print(f"{p}: 開けませんでした ({e})")


if __name__ == "__main__":
    main()
