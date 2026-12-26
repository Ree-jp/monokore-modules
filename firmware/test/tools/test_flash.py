"""マイコンの見分けと、複数台の流れのテスト。実機はいらない:  .venv/bin/python test/tools/test_flash.py"""
import contextlib
import io
import sys
from pathlib import Path
from types import SimpleNamespace as Obj
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import flash
import wifi

REPLIES = {  # esptool 5 の表示の形
    "/dev/cu.usbserial-A": ("ESP32-PICO-D4 (revision v1.1)", "4MB"),
    "/dev/cu.usbserial-B": ("ESP32-PICO-V3-02 (revision v3.0)", "8MB"),
    "/dev/cu.usbserial-C": ("ESP32-D0WDQ6-V3 (revision v3.0)", "16MB"),
    "/dev/cu.usbmodem1": ("ESP32-C6FH4 (QFN32) (revision v0.1)", "4MB"),
    "/dev/cu.usbmodem2": ("ESP32-S3 (QFN56) (revision v0.2)", "8MB"),
    "/dev/cu.usbserial-X": ("ESP32-D0WD-V3 (revision v3.1)", "4MB"),  # 知らないボード
}
EXPECT = ["nanoc6", "sticks3", "atom-matrix", "stickc-plus2", "core2"]  # ポート名の順


def run(ports, answers, fail=(), gone=()):
    uploads, setups = [], []

    def fake_run(command, **_):
        if "esptool" in command:
            chip, size = REPLIES[command[command.index("--port") + 1]]
            return Obj(stdout=f"Connected to X:\nChip type:          {chip}\n\nDetected flash size: {size}\n", returncode=0)
        if "upload" not in command:
            return Obj(returncode=0)  # ビルドだけ
        board, port = command[command.index("-e") + 1], command[-1]
        uploads.append((board, port))
        return Obj(returncode=int(port in fail))

    found = [Obj(device=p, vid=1) for p in ports] + [Obj(device="/dev/cu.Bluetooth-Incoming-Port", vid=None)]
    code = 0
    with (
        mock.patch.object(flash.list_ports, "comports", lambda: found),
        mock.patch.object(flash.subprocess, "run", fake_run),
        mock.patch.object(flash, "wait_port", lambda _, port: port not in gone),
        mock.patch("builtins.input", mock.Mock(side_effect=answers)),
        mock.patch.object(wifi, "setup", setups.append),
        mock.patch.object(sys, "argv", ["flash.py"]),
        contextlib.redirect_stdout(io.StringIO()),
    ):
        try:
            flash.main()
        except SystemExit as e:
            code = e.code
    return uploads, setups, code


known = sorted(p for p in REPLIES if not p.endswith("X"))
assert [flash.board_from(*REPLIES[p]) for p in known] == EXPECT

uploads, setups, code = run(known, ["", "n"])
assert uploads == list(zip(EXPECT, known)) and not setups and code == 0
assert run(known, ["9", "2,3", "n"])[0] == list(zip(EXPECT, known))[1:3]  # まちがえたらきき直す
assert run(known, ["n"])[0] == [] and run(known[:1], ["n"])[0] == []  # やめたら何も書かない
uploads, setups, code = run(known[:2], ["", "y"], fail=known[:1])  # 1台失敗しても続け、成功した分だけ設定する
assert len(uploads) == 2 and setups == [[(known[1], "StickS3")]] and code == 1
assert run(["/dev/cu.usbserial-X"], [""])[0] == []  # 知らないボードは勝手に書かない
assert run(["/dev/cu.usbserial-X"], ["5", "", "n"])[0] == [("core2", "/dev/cu.usbserial-X")]

uploads, _, code = run(known[:2], ["", "n"], gone=known[1:2])  # 消えたままの1台はとばし、残りは書き込む
assert uploads == [("nanoc6", known[0])] and code == 1

# 途中でUSBから消えても、もどってくれば続ける。もどらなければあきらめる
for seen, expect in (([True], True), ([False, False, True], True), ([False] * 9, False)):
    clock = iter(range(0, 1000, 30))
    with (
        mock.patch.object(flash.Path, "exists", mock.Mock(side_effect=seen)),
        mock.patch.object(flash.time, "sleep", lambda _: None),
        mock.patch.object(flash.time, "monotonic", lambda: next(clock)),
        contextlib.redirect_stdout(io.StringIO()),
    ):
        assert flash.wait_port("sticks3", "/dev/cu.usbmodem2") is expect


class FakePort:
    """設定すると証明書を出し、信頼するとつながる本体"""
    log: list = []

    def __init__(self, path, *_, **__): self.path, self.lines = path, []
    def __enter__(self): return self
    def __exit__(self, *_): pass
    def reset_input_buffer(self): self.lines.clear()
    def readline(self): return (self.lines.pop(0) + "\n").encode() if self.lines else b""

    def write(self, data):
        command = __import__("json").loads(data)
        FakePort.log.append((self.path, command["c"], command.get("name")))
        self.lines.append("ok")
        if command["c"] == "server":
            self.lines += ["wifi: trying eduroam", "wifi: dropped (reason 7)", 'cert: {"ssid":"eduroam","sha":"aa","name":"radius","issuer":"CA","until":"2027-01-01"}']
        if command["c"] == "trust":
            self.lines += ["wifi: 10.0.0.2", "connected (free heap 1)"]


with (
    mock.patch.object(wifi.serial, "Serial", FakePort),
    mock.patch.object(wifi.time, "sleep", lambda _: None),
    mock.patch.object(wifi.getpass, "getpass", lambda _: "x"),
    # Wi-Fi名, ID, 方式, 匿名ID, ほかも?, 2つ目の名前, ID, ほかも?, URL, 1台目の名前, 信頼, 2台目の名前(同じ証明書はきかない)
    mock.patch("builtins.input", mock.Mock(side_effect=["eduroam", "me@x", "", "", "y", "home", "", "", "https://x", "なか", "y", ""])),
    contextlib.redirect_stdout(io.StringIO()),
):
    assert wifi.setup([("p1", "A"), ("p2", "B")])
assert FakePort.log == [
    ("p1", "identify", None), ("p1", "name", "なか"), ("p1", "wifi", None), ("p1", "wifi", None), ("p1", "server", None), ("p1", "trust", None),
    ("p2", "identify", None), ("p2", "wifi", None), ("p2", "wifi", None), ("p2", "server", None), ("p2", "trust", None),
]
print("flash tools: OK")
