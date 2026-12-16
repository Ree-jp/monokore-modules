// monokore サーバー
//   /node … マイコンがつなぐWebSocket     /ui … スマホやPCの画面がつなぐWebSocket
//   値を受け取り、「つなぎ方」にそって計算し、表示するモジュールへ送る。
//
//   家で使う:     bun run start  → http://<このMacのIP>:8787
//   公開して使う: ACCESS_KEY を設定する(compose.yaml)。合言葉を知っている人と本体だけが使える
import { timingSafeEqual } from "node:crypto";
import { createSocket } from "node:dgram";
import { existsSync, mkdirSync, readFileSync, renameSync, writeFileSync } from "node:fs";
import { networkInterfaces } from "node:os";
import { join } from "node:path";
import type { ServerWebSocket } from "bun";
import { KEYS, OPS, ROLES } from "./public/meta.js";
import { climateDiff, linkItem, linkValue, makeLink, rawValue, type Link, type Source } from "./rules";

const PORT = Number(process.env.PORT ?? 8787);
const HTTPS_PORT = Number(process.env.HTTPS_PORT ?? 8443);
const BEACON_PORT = 8788;
const KEY = process.env.ACCESS_KEY ?? ""; // あるときは公開モード
if (KEY && !/^[\w-]{20,64}$/.test(KEY)) {
  console.error("ACCESS_KEY は英数字20〜64文字にしてください。例: openssl rand -hex 16");
  process.exit(1);
}
const DATA = process.env.DATA_DIR ?? join(import.meta.dir, "data");
const PUBLIC = join(import.meta.dir, "public");
const STALE_MS = 6000; // これより古い値は使わない
const HISTORY = 3 * 60 * 60; // 1秒ごとに3時間分

type Sock = ServerWebSocket<{ kind: "node" | "ui"; node?: string }>;
type Node = {
  id: string; name: string; board: string; role: string; want: string; outs: string[]; bright: number; quiet: boolean;
  problem: string; values: Record<string, number | null>; at: Record<string, number>; sock: Sock | null;
  sent: string; sentAt: number;
};

// ---- 保存するもの -----------------------------------------------------
mkdirSync(DATA, { recursive: true });
const STATE = join(DATA, "state.json");
let links: Link[] = [];
let autoDone = false; // 最初の自動接続は1回だけ。消したのに復活しないようにする
if (existsSync(STATE)) {
  try {
    const s = JSON.parse(readFileSync(STATE, "utf8"));
    links = s.links.map((l: any) => makeLink(l, l.id));
    autoDone = !!s.autoDone;
  } catch (e) {
    renameSync(STATE, `${STATE}.broken`);
    console.error(`state.json を読めなかったので ${STATE}.broken に移しました:`, e);
  }
}
function save() {
  writeFileSync(`${STATE}.tmp`, JSON.stringify({ autoDone, links }, null, 2));
  renameSync(`${STATE}.tmp`, STATE);
}
const newId = () => crypto.randomUUID().slice(0, 8);

// ---- 状態 -------------------------------------------------------------
const nodes = new Map<string, Node>();
const uis = new Set<Sock>();
const history = new Map<string, (number | null)[]>(); // "nodeId/key" または "link/id"
const times: number[] = [];
let dirty = true;

const lookup = (s: Source): number | null => {
  const n = nodes.get(s.node);
  if (!n?.sock || Date.now() - (n.at[s.key] ?? 0) > STALE_MS) return null;
  return n.values[s.key] ?? null;
};

function autoLink() {
  if (autoDone || links.length) return;
  const online = [...nodes.values()].filter((n) => n.sock);
  const env = online.filter((n) => n.role === "env").sort((a, b) => a.id.localeCompare(b.id));
  const seg = online.find((n) => n.role === "seg");
  if (env.length < 2 || !seg) return;
  links = climateDiff(env[0].id, env[1].id, seg.id, newId);
  autoDone = true;
  save();
  console.log(`自動接続: ${env[0].name} − ${env[1].name} → ${seg.name}`);
}

function zero(l: Link) {
  const raw = rawValue(l, lookup);
  if (raw === null) throw new Error("いまは値がないので、ゼロあわせできません");
  l.offset = +raw.toFixed(3);
}

// ---- マイコンから -----------------------------------------------------
const str = (v: unknown, max: number) => (typeof v === "string" ? v.slice(0, max) : "");

function fromNode(ws: Sock, m: any) {
  if (m.t === "hello") {
    const id = str(m.id, 40);
    if (!id) return;
    const old = nodes.get(id);
    if (old?.sock && old.sock !== ws) old.sock.close();
    ws.data.node = id;
    const role = Object.hasOwn(ROLES, m.role) ? m.role : "none";
    nodes.set(id, {
      id, role, name: str(m.name, 48) || id, board: str(m.board, 24), want: str(m.want, 12),
      outs: str(m.outs, 40).split(",").filter(Boolean), bright: Number(m.bright) || 0, quiet: m.quiet === true, problem: str(m.problem, 200),
      values: old?.role === role ? old.values : {}, at: old?.role === role ? old.at : {}, sock: ws, sent: "", sentAt: 0,
    });
    if (!old?.sock) console.log(`接続: ${str(m.name, 48)} (${id}, ${(ROLES as any)[role].label})`);
    autoLink();
    dirty = true;
    return;
  }
  const n = nodes.get(ws.data.node ?? "");
  if (!n || n.sock !== ws) return;
  if (m.t === "data" && m.v && typeof m.v === "object") {
    for (const key of Object.keys(KEYS))
      if (Object.hasOwn(m.v, key)) {
        n.values[key] = Number.isFinite(m.v[key]) ? m.v[key] : null;
        n.at[key] = Date.now(); // 本体の値は届いていてもセンサーが止まっていることがあるので、値ごとに見る
      }
    dirty = true;
  } else if (m.t === "event" && m.e === "hold") {
    // 表示モジュールのボタンを長押し → そこに出している値をぜんぶゼロあわせ
    for (const l of links) if (l.target === n.id && rawValue(l, lookup) !== null) zero(l);
    save();
    dirty = true;
  }
}

// ---- 画面から ---------------------------------------------------------
const NODE_COMMANDS = ["identify", "zero", "bright", "quiet", "name", "role"];

function fromUi(m: any) {
  const link = () => {
    const l = links.find((x) => x.id === m.id);
    if (!l) throw new Error("そのつなぎ方は、もうありません");
    return l;
  };
  switch (m.c) {
    case "addLink":
      if (links.length >= 50) throw new Error("つなぎ方が多すぎます");
      links.push(makeLink(m.link, newId()));
      autoDone = true;
      break;
    case "climate":
      links.push(...climateDiff(String(m.a), String(m.b), String(m.target), newId));
      autoDone = true;
      break;
    case "delLink":
      links = links.filter((l) => l !== link());
      break;
    case "swapLink": {
      const l = link();
      if (l.b) [l.a, l.b, l.offset] = [l.b, l.a, l.op === "a-b" || l.op === "abs" ? -l.offset : l.offset];
      break;
    }
    case "zeroLink": zero(link()); break;
    case "unzeroLink": link().offset = 0; break;
    case "forget":
      if (!nodes.get(m.id)?.sock) nodes.delete(m.id);
      return;
    case "node": {
      const n = nodes.get(m.id);
      if (!n?.sock) throw new Error("そのモジュールは、いまつながっていません");
      if (!NODE_COMMANDS.includes(m.cmd?.c)) throw new Error("その操作はできません");
      n.sock.send(JSON.stringify(m.cmd));
      return;
    }
    default: throw new Error("知らない操作です");
  }
  save();
}

function snapshot() {
  return JSON.stringify({
    t: "state",
    // 画面がBluetoothで本体を設定するときに使う。ここに届くのは合言葉を確認できた相手だけ
    setup: KEY ? { key: KEY } : { httpsPort: HTTPS_PORT },
    nodes: [...nodes.values()].map(({ sock, sent, sentAt, at, ...n }) => ({
      ...n, online: !!sock, values: Object.fromEntries(Object.keys(n.values).map((key) => [key, lookup({ node: n.id, key })])),
    })),
    links: links.map((l) => ({ ...l, value: linkValue(l, lookup), item: linkItem(l, lookup) })),
  });
}

// ---- 定期的にすること -------------------------------------------------
let lastSnapshot = "";
setInterval(() => {
  const now = Date.now();
  // つながりが切れた/古くなった値を画面にも反映するため、1秒に1回は必ず計算する
  if (!dirty && now % 1000 > 250) return;
  dirty = false;
  for (const n of nodes.values()) {
    if (!n.sock) continue;
    const items = links.filter((l) => l.target === n.id).map((l) => linkItem(l, lookup));
    const msg = JSON.stringify({ c: "show", items });
    // 変化がなくても3秒ごとに送る(マイコンは10秒届かないと「--」にする)
    if (msg === n.sent && now - n.sentAt < 3000) continue;
    if (!items.length && msg === n.sent) continue;
    n.sent = msg;
    n.sentAt = now;
    n.sock.send(msg);
  }
  const s = snapshot();
  if (s !== lastSnapshot) for (const u of uis) u.send(s);
  lastSnapshot = s;
}, 200);

setInterval(() => {
  times.push(Date.now());
  const put = (id: string, v: number | null) => {
    const h = history.get(id) ?? new Array(times.length - 1).fill(null);
    h.push(v);
    history.set(id, h);
  };
  for (const n of nodes.values()) for (const key of Object.keys(n.values)) put(`${n.id}/${key}`, lookup({ node: n.id, key }));
  for (const l of links) put(`link/${l.id}`, linkValue(l, lookup));
  for (const [id, h] of history) {
    if (h.length < times.length) h.push(null);
    if (h.length > HISTORY) h.shift();
    if (h.every((v) => v === null) && times.length % 60 === 0) history.delete(id);
  }
  if (times.length > HISTORY) times.shift();
}, 1000);

// ---- 記録を見る -------------------------------------------------------
/** グラフ用。直近10分を最大150点に間引く */
function recent() {
  const from = Math.max(0, times.length - 600);
  const step = Math.max(1, Math.ceil((times.length - from) / 150));
  const pick = <T,>(a: T[]) => a.slice(from).filter((_, i) => i % step === 0);
  return { t: pick(times), series: Object.fromEntries([...history].map(([id, h]) => [id, pick(h)])) };
}

/** every 秒ごとに1行。間の値は平均、一瞬のできごと(ゆれ・音・人など)は最大をとる。何もない行は出さない */
function csv(every: number) {
  const cell = (s: string) => `"${s.replaceAll('"', '""')}"`;
  const keyOf = (id: string) => {
    const [owner, key] = id.split("/");
    return owner === "link" ? links.find((l) => l.id === key)?.a.key : key;
  };
  const name = (id: string) => {
    const [owner, key] = id.split("/");
    if (owner !== "link") return `${nodes.get(owner)?.name ?? owner} ${(KEYS as any)[key].label}`;
    const l = links.find((x) => x.id === key);
    if (!l) return id;
    const nm = (s: Source | null) => (s ? nodes.get(s.node)?.name ?? s.node : "");
    return `${(OPS as any)[l.op].name((KEYS as any)[l.a.key].label)} (${nm(l.a)}${l.b ? ` / ${nm(l.b)}` : ""})`;
  };
  const cols = [...history.keys()].map((id) => {
    const key = keyOf(id);
    return { id, h: history.get(id)!, peak: key === "acc" || key === "snd" || !!(KEYS as any)[key ?? ""]?.bool };
  });
  const rows = [["日付", "時刻", ...cols.map((c) => name(c.id))].map(cell).join(",")];
  for (let i = 0; i < times.length; ) {
    const slot = Math.floor(times[i] / 1000 / every);
    let end = i + 1;
    while (every > 1 && end < times.length && Math.floor(times[end] / 1000 / every) === slot) end++;
    const values = cols.map(({ h, peak }) => {
      const v = h.slice(i, end).filter((x): x is number => x !== null);
      if (!v.length) return "";
      return +(peak ? Math.max(...v) : v.reduce((a, b) => a + b, 0) / v.length).toFixed(3);
    });
    // 日付と時刻を1つの欄にすると、Excelが「分:秒.0」と表示して細かい刻みに見えてしまう
    const t = new Date(every > 1 ? slot * every * 1000 : times[i]), tz = { timeZone: "Asia/Tokyo" };
    if (values.some((v) => v !== "")) rows.push([t.toLocaleDateString("ja-JP", tz), t.toLocaleTimeString("ja-JP", tz), ...values].join(","));
    i = end;
  }
  return "\uFEFF" + rows.join("\r\n"); // 先頭の印はExcelの文字化け防止
}

// ---- HTTP / WebSocket -------------------------------------------------
const FILES = new Set(["index.html", "app.js", "ble.js", "meta.js", "style.css"]);

const same = (a: string) => a.length === KEY.length && timingSafeEqual(Buffer.from(a), Buffer.from(KEY));
/** 本体は Authorization、画面は Cookie で合言葉を持ってくる */
function allowed(req: Request) {
  if (!KEY) return true;
  const bearer = req.headers.get("authorization")?.replace(/^Bearer /, "") ?? "";
  const cookie = req.headers.get("cookie")?.match(/(?:^|; )key=([\w-]+)/)?.[1] ?? "";
  return same(bearer) || same(cookie);
}

async function handler(req: Request, server: any) {
  const url = new URL(req.url);
  if (url.pathname === "/login" && req.method === "POST") {
    const key = (await req.text()).slice(0, 100);
    if (!KEY || !same(key)) return new Response("合言葉がちがいます", { status: 401 });
    return new Response("ok", { headers: { "set-cookie": `key=${KEY}; Path=/; Max-Age=31536000; HttpOnly; Secure; SameSite=Strict` } });
  }
  if ((url.pathname === "/node" || url.pathname === "/ui" || url.pathname.startsWith("/api/")) && !allowed(req))
    return new Response("合言葉が必要です", { status: 401 });
  if (url.pathname === "/node" || url.pathname === "/ui") {
    const kind = url.pathname.slice(1) as "node" | "ui";
    // ほかのWebサイトのページから勝手に操作されないようにする
    const origin = req.headers.get("origin");
    if (kind === "ui" && origin && new URL(origin).host !== req.headers.get("host")) return new Response("forbidden", { status: 403 });
    return server.upgrade(req, { data: { kind } }) ? undefined : new Response("WebSocketでつないでください", { status: 426 });
  }
  if (url.pathname === "/api/history") return Response.json(recent());
  if (url.pathname === "/api/csv")
    return new Response(csv([1, 10, 60].find((n) => String(n) === url.searchParams.get("every")) ?? 1), { headers: { "content-type": "text/csv; charset=utf-8", "content-disposition": 'attachment; filename="monokore.csv"' } });
  const file = url.pathname === "/" ? "index.html" : url.pathname.slice(1);
  if (!FILES.has(file)) return new Response("not found", { status: 404 });
  return new Response(Bun.file(join(PUBLIC, file)), { headers: { "cache-control": "no-cache" } });
}

const websocket = {
  idleTimeout: 60,
  maxPayloadLength: 16 * 1024,
  open(ws: Sock) {
    if (ws.data.kind !== "ui") return;
    uis.add(ws);
    ws.send(snapshot());
  },
  message(ws: Sock, raw: string | Buffer) {
    try {
      const m = JSON.parse(String(raw));
      if (ws.data.kind === "node") fromNode(ws, m);
      else {
        fromUi(m);
        dirty = true;
      }
    } catch (e) {
      const err = e instanceof Error ? e.message : String(e);
      if (ws.data.kind === "ui") ws.send(JSON.stringify({ t: "error", err }));
      else console.error(`${ws.data.node ?? "?"}: ${err}`);
    }
  },
  close(ws: Sock) {
    uis.delete(ws);
    const n = nodes.get(ws.data.node ?? "");
    if (n?.sock === ws) {
      n.sock = null;
      dirty = true;
      console.log(`切断: ${n.name}`);
    }
  },
};

/** スマホのChromeはhttpsのページでしかBluetoothを使えない。そのための自己署名証明書 */
function certificate() {
  const key = join(DATA, "key.pem"), cert = join(DATA, "cert.pem");
  if (!existsSync(key) || !existsSync(cert)) {
    const r = Bun.spawnSync(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "800", "-subj", "/CN=monokore",
      "-addext", "subjectAltName=DNS:localhost", "-keyout", key, "-out", cert]);
    if (r.exitCode !== 0) return null;
  }
  return { key: Bun.file(key), cert: Bun.file(cert) };
}

Bun.serve({ port: PORT, fetch: handler, websocket } as any);
// 公開モードでは、httpsは前段のサーバーにまかせ、本体にはURLを直接設定する
const tls = KEY ? null : certificate();
if (tls) Bun.serve({ port: HTTPS_PORT, fetch: handler, websocket, tls } as any);

// ---- マイコンに居場所を知らせる ---------------------------------------
const lan = () => Object.values(networkInterfaces()).flat().filter((i) => i && i.family === "IPv4" && !i.internal) as { address: string; netmask: string }[];

const udp = createSocket("udp4");
udp.on("error", (e) => console.error("UDP:", e.message));
if (!KEY) udp.bind(0, () => {
  udp.setBroadcast(true);
  setInterval(() => {
    for (const { address, netmask } of lan()) {
      const mask = netmask.split(".").map(Number);
      const to = address.split(".").map((b, i) => (Number(b) | (~mask[i] & 255))).join(".");
      udp.send(`MONOKORE1 ${PORT}`, BEACON_PORT, to, () => {}); // 送れないネットワークは無視してよい
    }
  }, 2000);
});

console.log("\n📦 monokore サーバーが動いています\n");
if (KEY) console.log(`   ポート ${PORT} で待っています（公開モード）`);
else for (const { address } of lan()) {
  console.log(`   見る・つなぐ      http://${address}:${PORT}`);
  if (tls) console.log(`   Bluetoothの設定   https://${address}:${HTTPS_PORT}  （警告が出たら「詳細設定」→「アクセスする」）\n`);
}
console.log(`   このMacで見る     http://localhost:${PORT}\n`);
