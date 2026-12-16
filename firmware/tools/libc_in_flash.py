"""初代ESP32用: Wi-Fi + Bluetooth + M5Unified だと高速メモリ(IRAM)が数KB足りなくなる。
時刻・文字・入出力などの標準Cライブラリをフラッシュに置いて空ける。
ESP-IDF の設定 CONFIG_SPIRAM_CACHE_LIBTIME_IN_IRAM=n などと同じ考え方。
フラッシュが止まっている間にも使われうる mem* / str* / ジャンプ / ロックは高速メモリに残す。

配布されている sections.ld は書きかえず、ビルドフォルダに直したものを作って優先させる。"""
import re
from pathlib import Path

Import("env")

KEEP = re.compile(r"mem|str|bzero|longjmp|setjmp|lock")
LINE = re.compile(r"^ *\*libc\.a:libc_a-(\w+)\.\*\(\.literal \.literal\.\* \.text \.text\.\*\)\n", re.M)
FLASH = "    *(.stub)\n"  # フラッシュ側の置き場所の目印

libs = Path(env.PioPlatform().get_package_dir("framework-arduinoespressif32-libs"))
text = (libs / env.BoardConfig().get("build.mcu") / "ld" / "sections.ld").read_text()
start, end = text.index("_iram_text_start"), text.index(".flash.text :")
iram = text[start:end]
moved = [m.group(0) for m in LINE.finditer(iram) if not KEEP.search(m.group(1))]
if len(moved) < 20 or text.count(FLASH) != 1:
    raise SystemExit("tools/libc_in_flash.py: sections.ld の形が変わっています。platform の版を確認してください")
iram = LINE.sub(lambda m: m.group(0) if KEEP.search(m.group(1)) else "", iram)
text = (text[:start] + iram + text[end:]).replace(FLASH, FLASH + "".join(moved))

out = Path(env.subst("$BUILD_DIR")) / "ld"
out.mkdir(parents=True, exist_ok=True)
(out / "sections.ld").write_text(text)
env.Prepend(LIBPATH=[str(out)])
