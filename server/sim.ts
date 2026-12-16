// 実機がなくても試せる、にせもののモジュール。別のターミナルで: bun run sim
//   ENV×2 と 7セグ のほか、--all をつけると全種類が出る
const url = process.env.URL_NODE ?? "ws://localhost:8787/node";
const t0 = Date.now();
const sec = () => (Date.now() - t0) / 1000;
const jitter = (n: number) => (Math.random() - 0.5) * n;

type Fake = { id: string; name: string; board: string; role: string; outs: string; every: number; v?: () => Record<string, number | null> };
const fakes: Fake[] = [
  { id: "mono-sim001", name: "いえのなか", board: "NanoC6", role: "env", outs: "led", every: 1000,
    v: () => ({ temp: 24 + 6 * Math.exp(-sec() / 600) + jitter(0.1), hum: 52 + jitter(0.6), pres: 1012.4 + jitter(0.1) }) },
  { id: "mono-sim002", name: "いえのそと", board: "NanoC6", role: "env", outs: "led", every: 1000,
    v: () => ({ temp: 18.5 + Math.sin(sec() / 60) * 0.4 + jitter(0.1), hum: 39 + jitter(0.6), pres: 1012.1 + jitter(0.1) }) },
  { id: "mono-sim003", name: "すうじパネル", board: "AtomMatrix", role: "seg", outs: "led,seg", every: 0 },
];
if (process.argv.includes("--all"))
  fakes.push(
    { id: "mono-sim004", name: "きょりそくてい", board: "StickS3", role: "tof", outs: "lcd,beep", every: 100, v: () => ({ dist: 60 + Math.sin(sec() / 4) * 45 }) },
    { id: "mono-sim005", name: "おもさはかり", board: "StickCPlus2", role: "scale", outs: "lcd,beep", every: 200, v: () => ({ wt: 320 + jitter(0.4) }) },
    { id: "mono-sim006", name: "おやモニター", board: "Core2", role: "imu", outs: "lcd,beep", every: 200, v: () => ({ acc: 1 + (Math.sin(sec()) > 0.95 ? 2 : 0) + jitter(0.02) }) },
    { id: "mono-sim007", name: "ひとセンサー", board: "NanoC6", role: "tmos", outs: "led", every: 250, v: () => ({ pir: +(sec() % 20 > 10), mot: +(sec() % 20 > 17) }) },
  );

for (const f of fakes) {
  let name = f.name, bright = 50, last = "";
  const connect = () => {
    const ws = new WebSocket(url);
    const hello = () => ws.send(JSON.stringify({ t: "hello", id: f.id, name, board: f.board, role: f.role, want: "auto", outs: f.outs, bright, fw: "sim" }));
    let timer: Timer | undefined;
    ws.onopen = () => {
      hello();
      if (f.v) timer = setInterval(() => ws.send(JSON.stringify({ t: "data", v: f.v!() })), f.every);
    };
    ws.onmessage = (e) => {
      const m = JSON.parse(String(e.data));
      if (m.c === "name") { name = m.name; hello(); }
      else if (m.c === "bright") { bright = m.v; hello(); }
      else if (m.c === "show") {
        const line = m.items.map((i: any) => `${i.l} ${i.v === null ? "--" : i.v.toFixed(i.d)}${i.u}${i.a ? " !!" : ""}`).join(" | ");
        if (line !== last) console.log(`[${name}] 表示: ${(last = line) || "(じぶんの値)"}`);
      } else console.log(`[${name}] ${JSON.stringify(m)}`);
    };
    ws.onclose = () => { clearInterval(timer); setTimeout(connect, 2000); };
  };
  connect();
}
