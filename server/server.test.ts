// 本物のサーバーを立てて、マイコン役と画面役でつなぐ通しテスト
import { afterAll, beforeAll, expect, test } from "bun:test";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

const PORT = 18787;
const dir = mkdtempSync(join(tmpdir(), "monokore-"));
let proc: ReturnType<typeof Bun.spawn>;
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

async function until<T>(f: () => T | undefined | false, what: string): Promise<T> {
  for (let i = 0; i < 100; i++) {
    const v = f();
    if (v) return v;
    await sleep(50);
  }
  throw new Error(`時間切れ: ${what}`);
}

function client(path: string) {
  const got: any[] = [];
  const ws = new WebSocket(`ws://localhost:${PORT}${path}`);
  ws.onmessage = (e) => got.push(JSON.parse(String(e.data)));
  const ready = new Promise((r) => (ws.onopen = r));
  return { got, ready, send: (m: object) => ws.send(JSON.stringify(m)), close: () => ws.close(), last: (f: (m: any) => boolean) => got.findLast(f) };
}

async function node(id: string, role: string) {
  const c = client("/node");
  await c.ready;
  c.send({ t: "hello", id, name: id, board: "test", role, want: "auto", outs: "led", bright: 50 });
  return c;
}

beforeAll(async () => {
  proc = Bun.spawn(["bun", join(import.meta.dir, "server.ts")], {
    env: { ...process.env, PORT: String(PORT), HTTPS_PORT: "18443", DATA_DIR: dir }, stdout: "ignore", stderr: "inherit",
  });
  for (let i = 0; i < 100; i++) {
    if (await fetch(`http://localhost:${PORT}/`).then((r) => r.ok, () => false)) return;
    await sleep(50);
  }
  throw new Error("サーバーが起動しません");
});
afterAll(() => {
  proc.kill();
  rmSync(dir, { recursive: true });
});

test("温湿度2台と7セグがそろうと、差が7セグに届く", async () => {
  const a = await node("a", "env"), b = await node("b", "env"), seg = await node("seg", "seg"), ui = client("/ui");
  a.send({ t: "data", v: { temp: 25, hum: 60 } });
  b.send({ t: "data", v: { temp: 18.5, hum: 40 } });
  const show = await until(() => seg.last((m) => m.items?.[0]?.v === 6.5), "差の表示");
  expect(show.items.map((i: any) => [i.l, i.v, i.s])).toEqual([["おんどの差", 6.5, "C"], ["しつどの差", 20, "H"]]);

  // 7セグのボタン長押し = ゼロあわせ
  seg.send({ t: "event", e: "hold" });
  await until(() => seg.last(() => true).items[0].v === 0, "ゼロあわせ");
  a.send({ t: "data", v: { temp: 26, hum: 60 } });
  await until(() => seg.last(() => true).items[0].v === 1, "ゼロあわせ後の差");

  // 画面からの操作がモジュールに届く / できない操作はことわる
  ui.send({ c: "node", id: "a", cmd: { c: "identify" } });
  await until(() => a.last((m) => m.c === "identify"), "光らせる");
  ui.send({ c: "node", id: "a", cmd: { c: "wifi", ssid: "x" } });
  await until(() => ui.last((m) => m.t === "error"), "ことわる");
  expect(a.last((m) => m.c === "wifi")).toBeUndefined();

  // 片方が切れたら、古い値で計算しつづけない
  b.close();
  await until(() => seg.last(() => true).items[0].v === null, "切断後の表示");

  // ぜんぶ消したら、勝手に復活しない
  for (const l of ui.last((m) => m.t === "state").links) ui.send({ c: "delLink", id: l.id });
  await until(() => seg.last(() => true).items.length === 0, "つなぎ方を消す");
  await node("b", "env");
  await sleep(500);
  expect(ui.last((m) => m.t === "state").links).toEqual([]);
}, 20000);

test("ほかのサイトのページからは操作できない", async () => {
  const r = await fetch(`http://localhost:${PORT}/ui`, { headers: { origin: "http://evil.example", upgrade: "websocket" } });
  expect(r.status).toBe(403);
});

test("公開モードでは、合言葉がないと見ることも操作することもできない", async () => {
  const KEY = "test-key-0123456789abcdef", P = 18788, base = `http://localhost:${P}`;
  const d = mkdtempSync(join(tmpdir(), "monokore-"));
  const s = Bun.spawn(["bun", join(import.meta.dir, "server.ts")], { env: { ...process.env, PORT: String(P), ACCESS_KEY: KEY, DATA_DIR: d }, stdout: "ignore", stderr: "inherit" });
  try {
    for (let i = 0; i < 100 && !(await fetch(base).then((r) => r.ok, () => false)); i++) await sleep(50);
    for (const path of ["/api/history", "/api/csv", "/ui", "/node"]) {
      expect((await fetch(base + path)).status).toBe(401);
      expect((await fetch(base + path, { headers: { authorization: "Bearer wrong" } })).status).toBe(401);
    }
    expect((await fetch(`${base}/login`, { method: "POST", body: "wrong" })).status).toBe(401);
    expect((await fetch(`${base}/login`, { method: "POST", body: "" })).status).toBe(401);
    const cookie = (await fetch(`${base}/login`, { method: "POST", body: KEY })).headers.get("set-cookie")!;
    expect(cookie).toContain("HttpOnly");
    expect((await fetch(`${base}/api/history`, { headers: { cookie: cookie.split(";")[0] } })).status).toBe(200);
    const ws = new WebSocket(`ws://localhost:${P}/node`, { headers: { authorization: `Bearer ${KEY}` } } as any);
    await new Promise((ok, ng) => ((ws.onopen = ok), (ws.onerror = ng)));
    ws.close();
  } finally {
    s.kill();
    rmSync(d, { recursive: true });
  }
}, 15000);

test("本体の値だけ届きつづけても、止まったセンサーの値は古いまま使わない", async () => {
  const n = await node("board", "env"), ui = client("/ui");
  const values = () => ui.last((m) => m.t === "state")?.nodes.find((x: any) => x.id === "board")?.values;
  n.send({ t: "data", v: { temp: 20 } });
  await until(() => values()?.temp === 20, "温度");
  const timer = setInterval(() => n.send({ t: "data", v: { acc: 1.5, rssi: -60 } }), 500);
  try {
    await until(() => values()?.acc === 1.5, "本体の値");
    await sleep(6500); // STALE_MS より長く
    expect(values()).toEqual({ temp: null, acc: 1.5, rssi: -60 });
  } finally {
    clearInterval(timer);
    n.close();
    ui.close();
  }
}, 15000);

test("CSVは日付と時刻が別の列で、間隔をえらべて、何もない行は出さない", async () => {
  const n = await node("csv", "env");
  const timer = setInterval(() => n.send({ t: "data", v: { temp: 21.5, acc: 1.25 } }), 200);
  try {
    await sleep(3500);
    const get = async (q: string) => (await (await fetch(`http://localhost:${PORT}/api/csv${q}`)).text()).split("\r\n").map((l) => l.split(","));
    const rows = await get("?every=1"), head = rows[0];
    expect(head.slice(0, 2).join()).toContain('"日付","時刻"');
    const temp = head.indexOf('"csv おんど"'), last = rows.at(-1)!;
    expect(last[0]).toMatch(/^\d{4}\/\d{1,2}\/\d{1,2}$/);
    expect(last[1]).toMatch(/^\d{1,2}:\d\d:\d\d$/);
    expect(last[temp]).toBe("21.5");
    expect(rows.slice(1).every((r) => r.slice(2).some((v) => v !== ""))).toBe(true);
    const minute = await get("?every=60");
    expect(minute.length).toBeLessThan(rows.length);
    expect(minute.at(-1)![1]).toMatch(/:00$/);
  } finally {
    clearInterval(timer);
    n.close();
  }
}, 15000);
