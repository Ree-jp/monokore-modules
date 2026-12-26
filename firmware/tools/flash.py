"""USBでつないだマイコンを見分けて、まとめて書き込む。ふつうは flash.command から使う。"""
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from serial.tools import list_ports  # PlatformIO と一緒に入っている

import wifi

ROOT = Path(__file__).resolve().parent.parent
BOARDS = {
    "nanoc6": "NanoC6",
    "atom-matrix": "Atom Matrix",
    "sticks3": "StickS3",
    "stickc-plus2": "StickC Plus2",
    "core2": "Core2",
}


def board_from(chip: str, flash: str) -> str | None:
    """チップの名前とフラッシュの大きさから種類を決める。分からなければ None"""
    if chip.startswith("ESP32-C6"):
        return "nanoc6"
    if chip.startswith("ESP32-S3"):
        return "sticks3"
    if chip.startswith("ESP32-PICO-V3-02"):
        return "stickc-plus2"
    if chip.startswith(("ESP32-PICO-D4", "ESP32-PICO-V3")):
        return "atom-matrix"
    if chip.startswith("ESP32-D0WD") and flash == "16MB":
        return "core2"
    return None


def parse(text: str) -> tuple[str, str]:
    chip = re.search(r"^Chip type:\s*(.+?)\s*$", text, re.M)
    flash = re.search(r"^Detected flash size:\s*(\S+)", text, re.M)
    return chip[1] if chip else "", flash[1] if flash else ""


def ask_chip(port: str) -> tuple[str, str]:
    """本体に種類をきく。読むだけで、本体は1回再起動する"""
    command = [sys.executable, "-m", "esptool", "--port", port, "--connect-attempts", "3", "flash-id"]
    try:
        done = subprocess.run(command, capture_output=True, text=True, timeout=40, check=False)
    except subprocess.TimeoutExpired:
        return "", ""
    return parse(done.stdout)


def choose_board(port: str, chip: str) -> str | None:
    print(f"\n{port} の種類が分かりませんでした（{chip or '返事なし'}）。どれですか？")
    for i, name in enumerate(BOARDS.values(), 1):
        print(f"  {i}) {name}")
    answer = input("番号（書き込まないならEnter）: ").strip()
    return list(BOARDS)[int(answer) - 1] if answer.isdigit() and 1 <= int(answer) <= len(BOARDS) else None


def pick(answer: str, count: int) -> list[int] | None:
    """「1,3」→ [0, 2]。空なら全部、読めなければ None"""
    words = re.split(r"[\s,、]+", answer.strip()) if answer.strip() else []
    if not words:
        return list(range(count))
    if not all(w.isdigit() and 1 <= int(w) <= count for w in words):
        return None
    return sorted({int(w) - 1 for w in words})


def find() -> list[tuple[str, str]]:
    ports = sorted(p.device for p in list_ports.comports() if p.vid is not None)
    if not ports:
        sys.exit(
            "ERROR: マイコンが見つかりません。データ通信できるUSBケーブルでつないでください。\n"
            "  NanoC6で見つからないとき: 本体のボタンを押しながらUSBをさすと書き込みモードになります。"
        )
    print(f"{len(ports)}台見つかりました。種類を調べています…")
    with ThreadPoolExecutor(len(ports)) as pool:
        answers = list(pool.map(ask_chip, ports))

    found = []
    for port, (chip, flash) in zip(ports, answers):
        board = board_from(chip, flash) or choose_board(port, chip)
        if board:
            found.append((board, port))
            print(f"  {len(found)}) {BOARDS[board]:<13} {port}  [{chip} {flash}]")
    if not found:
        sys.exit("書き込む相手がありません")

    # ほかの作品のマイコンがまざっていることもあるので、上書きの前に必ず確かめる
    print("\nいま入っているプログラムは上書きされます。")
    while True:
        if len(found) == 1:
            answer = input("書き込みますか？ [Y/n] ").strip().lower()
            if answer in ("", "y", "yes"):
                return found
        else:
            answer = input("全部に書き込むならEnter、えらぶなら番号（例 1,3）、やめるなら n: ").strip().lower()
            chosen = None if answer in ("n", "q") else pick(answer, len(found))
            if chosen is not None:
                return [found[i] for i in chosen]
        if answer in ("n", "no", "q"):
            sys.exit("やめました。何も書き込んでいません")


def wait_port(board: str, port: str, seconds: int = 120) -> bool:
    """種類を調べたときの再起動で、USBから消える本体がある(StickS3など)。消えていたら、つなぎ直すのを待つ"""
    if Path(port).exists():
        return True
    print(f"\n{BOARDS[board]} がUSBから見えなくなりました。書き込みモードにしてください（{seconds}秒待ちます）。")
    if board == "sticks3":
        print("  USBをつないだまま、横の電源ボタンを約2秒長押しし、中の緑のLEDが点滅したらはなす")
    elif board == "nanoc6":
        print("  本体のボタンを押しながらUSBをさし直す")
    else:
        print("  USBケーブルをさし直す")
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if Path(port).exists():
            time.sleep(1)  # つながった直後は開けないことがある
            return True
        time.sleep(0.5)
    print(f"ERROR: {port} が見つかりませんでした")
    return False


def flash(board: str, port: str) -> bool:
    print(f"\n===== {BOARDS[board]} ({port}) に書き込みます =====", flush=True)
    build = [ROOT / "pio", "run", "-e", board]
    # ビルドには時間がかかるので先にすませ、書き込む直前にポートを確かめる
    if subprocess.run(build, check=False).returncode != 0 or not wait_port(board, port):
        return False
    return subprocess.run([*build, "-t", "upload", "--upload-port", port], check=False).returncode == 0


def main() -> None:
    args = sys.argv[1:]
    if args and args[0] not in BOARDS:
        sys.exit(f"種類は {' / '.join(BOARDS)} のどれかにしてください")
    if len(args) >= 2:
        targets = [(args[0], args[1])]
    else:
        targets = find()
        if args:  # 種類だけ指定されたら、その種類だけ
            targets = [t for t in targets if t[0] == args[0]] or sys.exit(f"{BOARDS[args[0]]} はつながっていません")

    done = [(target, flash(*target)) for target in targets]
    print("\n----- 結果 -----")
    for (board, port), ok in done:
        print(f"  {'○ 成功' if ok else '× 失敗'}  {BOARDS[board]} ({port})")

    ready = [(port, BOARDS[board]) for (board, port), ok in done if ok]
    if ready and input("\n続けてUSBでWi-Fiを設定しますか？（スマホのBluetoothでもできます）[y/N] ").strip().lower() == "y":
        wifi.setup(ready)
    if not all(ok for _, ok in done):
        sys.exit(1)


if __name__ == "__main__":
    try:
        main()
    except (KeyboardInterrupt, EOFError):
        sys.exit("\nやめました")
