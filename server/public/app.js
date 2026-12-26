import { KEYS, builtinOf, OPS, ROLES, fmt, isDiff, segText } from "./meta.js";
import { Module, supported } from "./ble.js";

const $ = (s, root = document) => root.querySelector(s);
/** 要素を作る。文字は必ずテキストとして入れる(名前にタグが入っていても安全) */
function el(tag, props = {}, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) k.startsWith("on") || k in e ? (e[k] = v) : e.setAttribute(k, v);
  e.append(...kids.filter((k) => k !== null && k !== undefined && k !== false));
  return e;
}
const NS = "http://www.w3.org/2000/svg";
const svg = (tag, attrs) => {
  const e = document.createElementNS(NS, tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  return e;
};

let state = { nodes: [], links: [] };
let hist = { t: [], series: {} };
let ws;

// ---- サーバーとの通信 -------------------------------------------------
const send = (m) => (ws?.readyState === 1 ? ws.send(JSON.stringify(m)) : toast("サーバーにつながっていません"));

/** 公開サーバーでは合言葉がいる。https://…/#k=合言葉 のリンクなら入力しなくてよい */
async function login(key) {
  const r = await fetch("/login", { method: "POST", body: key });
  if (r.ok) $("#key-dialog").close();
  else $("#key-form .error").textContent = "合言葉がちがいます";
  return r.ok;
}
async function start() {
  const key = new URLSearchParams(location.hash.slice(1)).get("k");
  if (key) {
    history.replaceState(null, "", "/"); // 画面を人に見せても合言葉が残らないように
    await login(key);
  }
  const r = await fetch("/api/history").catch(() => null);
  if (r?.status === 401) return $("#key-dialog").open || $("#key-dialog").showModal();
  connect();
  loadHistory();
  setInterval(loadHistory, 5000);
}
$("#key-form").onsubmit = async (e) => {
  e.preventDefault();
  if (await login(e.target.elements.key.value.trim())) start();
};
$("#key-dialog").oncancel = (e) => e.preventDefault();

function connect() {
  ws = new WebSocket(`${location.protocol === "https:" ? "wss" : "ws"}://${location.host}/ui`);
  ws.onmessage = (e) => {
    const m = JSON.parse(e.data);
    if (m.t === "error") return toast(m.err);
    state = m;
    render();
  };
  ws.onclose = () => {
    $("#status").textContent = "サーバーにつながっていません。つなぎ直しています…";
    setTimeout(connect, 1500);
  };
}

async function loadHistory() {
  try {
    const r = await fetch("/api/history");
    if (!r.ok) return;
    hist = await r.json();
    for (const s of document.querySelectorAll(".spark")) drawSpark(s);
  } catch {} // サーバーが止まっている間は前のグラフのままにする
}

let toastTimer;
function toast(text) {
  const t = $("#toast");
  t.textContent = text;
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => (t.hidden = true), 4000);
}

// ---- 7セグの絵 --------------------------------------------------------
const SEGS = { 0: "abcdef", 1: "bc", 2: "abged", 3: "abgcd", 4: "fgbc", 5: "afgcd", 6: "afgedc", 7: "abcf", 8: "abcdefg", 9: "abcdfg", C: "adef", H: "bcefg", L: "def", i: "c", o: "cdeg", "-": "g" };
const BARS = { a: "6,0 28,0 24,5 10,5", g: "6,30 10,27 24,27 28,30 24,33 10,33", d: "10,55 24,55 28,60 6,60", f: "4,2 9,7 9,25 4,29", b: "30,2 30,29 25,25 25,7", e: "4,31 9,35 9,53 4,58", c: "30,31 30,58 25,53 25,35" };
function segDisplay(text, label) {
  const root = svg("svg", { class: "seg", viewBox: "0 0 168 60", role: "img", "aria-label": label });
  let i = -1;
  for (const ch of text) {
    if (ch === ".") {
      root.append(svg("circle", { class: "on", cx: i * 43 + 37, cy: 57, r: 3 }));
      continue;
    }
    i++;
    for (const [s, pts] of Object.entries(BARS)) {
      const p = svg("polygon", { points: pts, transform: `translate(${i * 43} 0)`, class: (SEGS[ch] ?? "").includes(s) ? "on" : "off" });
      root.append(p);
    }
  }
  return root;
}

// ---- 小さいグラフ(直近10分) -------------------------------------------
function drawSpark(box) {
  const data = hist.series[box.dataset.id] ?? [];
  const pts = data.map((v, i) => [i, v]).filter(([, v]) => v !== null);
  box.hidden = pts.length < 3;
  if (box.hidden) return;
  const key = KEYS[box.dataset.key];
  const vs = pts.map(([, v]) => v);
  // ほとんど動いていないのに大きくゆれて見えないよう、最低の幅を決めておく
  const min = Math.min(...vs), max = Math.max(...vs), pad = Math.max(0, (key.diff[1] * 0.1 - (max - min)) / 2);
  const x = (i) => (i / (data.length - 1)) * 130, y = (v) => 42 - ((v - min + pad) / (max - min + pad * 2 || 1)) * 40;
  let d = "", gap = true;
  data.forEach((v, i) => {
    if (v === null) return (gap = true);
    d += `${gap ? "M" : "L"}${x(i).toFixed(1)} ${y(v).toFixed(1)}`;
    gap = false;
  });
  const g = svg("svg", { viewBox: "0 0 130 44", preserveAspectRatio: "none", "aria-hidden": "true" });
  g.append(svg("path", { d }));
  box.replaceChildren(g);
  box.onpointermove = (e) => {
    const r = box.getBoundingClientRect();
    const i = Math.round(Math.min(1, Math.max(0, (e.clientX - r.left) / r.width)) * (data.length - 1));
    box.querySelectorAll("line, output").forEach((n) => n.remove());
    g.append(svg("line", { x1: x(i), x2: x(i), y1: 0, y2: 44 }));
    const ago = Math.round((hist.t.at(-1) - hist.t[i]) / 1000);
    const when = ago < 5 ? "いま" : ago < 60 ? `${ago}秒前` : `${Math.round(ago / 60)}分前`;
    box.append(el("output", {}, `${when} ${fmt(box.dataset.key, data[i], box.dataset.op)}${key.unit}`));
  };
  box.onpointerleave = () => box.querySelectorAll("line, output").forEach((n) => n.remove());
}
function spark(id, key, op = "a") {
  const s = el("div", { className: "spark" });
  Object.assign(s.dataset, { id, key, op });
  drawSpark(s);
  return s;
}

// ---- 表示 -------------------------------------------------------------
const nodeOf = (id) => state.nodes.find((n) => n.id === id);
const nameOf = (id) => nodeOf(id)?.name ?? `${id}（未接続）`;
const canShow = (n) => n.outs.length > 0;

/** 作りは同じで数字だけ変わったときは、押しかけのボタンを作り直さないように中の数字だけ入れかえる */
const shapes = new Map();
function keep(box, shape, build, update) {
  const s = JSON.stringify(shape);
  if (shapes.get(box) !== s) {
    shapes.set(box, s);
    box.replaceChildren(...build());
  }
  update();
}

function linkCard(l) {
  const key = KEYS[l.a.key], two = OPS[l.op].two;
  const chip = (id, sub) => el("span", { className: "chip" }, el("small", {}, sub), nameOf(id));
  const sign = (t) => el("span", { className: "sign" }, t);
  const formula = el("div", { className: "formula" });
  if (two && !isDiff(l.op)) formula.append(`${OPS[l.op].label}：`);
  formula.append(chip(l.a.node, key.label));
  if (two) formula.append(sign(l.op === "a-b" ? "−" : l.op === "abs" ? "と" : "・"), chip(l.b.node, key.label));
  if (l.op === "abs") formula.append("のちがい");
  formula.append(sign("→"), chip(l.target, "出す場所"));
  return el("article", { className: "card link" },
    formula,
    el("div", { "data-seg": l.id }),
    el("div", { className: "acts" },
      el("button", { onclick: () => send({ c: "zeroLink", id: l.id }) }, "ゼロあわせ"),
      l.offset !== 0 && el("button", { onclick: () => send({ c: "unzeroLink", id: l.id }) }, "ゼロあわせをやめる"),
      l.op === "a-b" && el("button", { onclick: () => send({ c: "swapLink", id: l.id }) }, "AとBを入れかえる"),
      el("button", { onclick: () => send({ c: "delLink", id: l.id }) }, "消す"),
      el("p", { className: "note", "data-note": l.id })));
}

function renderLinks() {
  const box = $("#links");
  const env = state.nodes.filter((n) => n.role === "env" && n.online);
  const outs = state.nodes.filter((n) => n.online && canShow(n) && !env.slice(0, 2).includes(n));
  const out = outs.find((n) => n.role === "seg") ?? outs[0];
  const recipe = !state.links.length && env.length >= 2 && out;
  const names = state.nodes.map((n) => [n.id, n.name]);
  keep(box, [state.links.map(({ value, item, ...l }) => l), names, recipe ? [env[0].id, env[1].id, out.id] : 0], () => {
    if (state.links.length) return state.links.map(linkCard);
    return [el("div", { className: "empty" },
      el("p", {}, "モジュールどうしをつなぐと、たとえば「2つの温度の差」を7セグに出せます。"),
      recipe
        ? el("button", { className: "ink", onclick: () => send({ c: "climate", a: env[0].id, b: env[1].id, target: out.id }) }, `${env[0].name} と ${env[1].name} の温度差・湿度差を ${out.name} に出す`)
        : el("p", {}, "温湿度モジュールを2つと7セグをつなぐと、自動でつながります。"))];
  }, () => {
    for (const l of state.links) {
      const { item } = l, text = segText(item.v, item.d, item.s);
      const slot = $(`[data-seg="${l.id}"]`, box);
      if (slot.dataset.text !== text) {
        slot.dataset.text = text;
        slot.replaceChildren(segDisplay(text, `${item.l} ${fmt(l.a.key, item.v, l.op)}${item.u}`));
      }
      const note = $(`[data-note="${l.id}"]`, box);
      const zeroed = l.offset !== 0 ? `（ゼロあわせ ${l.offset > 0 ? "−" : "+"}${Math.abs(l.offset).toFixed(Math.max(1, item.d))}）` : "";
      const rule = l.alert ? `　${l.alert.v}${item.u}より${l.alert.cmp === ">" ? "大きい" : "小さい"}とお知らせ` : "";
      note.textContent = `${item.l} ${fmt(l.a.key, item.v, l.op)}${item.u}${zeroed}${rule}`;
      note.classList.toggle("alerting", item.a);
    }
  });
}

function nodeCard(n) {
  const cmd = (c) => () => send({ c: "node", id: n.id, cmd: { c } });
  const shown = state.links.filter((l) => l.target === n.id).map((l) => OPS[l.op].name(KEYS[l.a.key].label));
  return el("article", { className: `card node${n.online ? "" : " offline"}` },
    el("h3", {}, n.name),
    el("p", { className: "sub" }, `${ROLES[n.role].label}・${n.board}${n.quiet && n.outs.includes("beep") ? "・音なし" : ""}${n.online ? "" : "・つながっていません"}`),
    n.problem && el("p", { className: "problem" }, n.problem),
    el("div", { className: "body" },
      ...ROLES[n.role].keys.filter((k) => k in n.values).map((k) => el("div", { className: "value" },
        el("div", {}, el("div", { className: "name" }, KEYS[k].label), el("div", { className: "num" }, el("span", { "data-val": `${n.id}/${k}` }), el("small", {}, KEYS[k].unit))),
        spark(`${n.id}/${k}`, k))),
      builtinOf(n).length > 0 && el("dl", { className: "builtin", "aria-label": "マイコン本体の値" },
        ...builtinOf(n).map((k) => el("div", {}, el("dt", {}, KEYS[k].label), el("dd", {}, el("span", { "data-val": `${n.id}/${k}` }), KEYS[k].unit)))),
      shown.length > 0 && el("p", { className: "note" }, `表示中：${shown.join("、")}`)),
    el("div", { className: "acts" },
      n.online && el("button", { onclick: cmd("identify") }, "光らせる"),
      n.online && n.role === "scale" && el("button", { onclick: cmd("zero") }, "ゼロにする"),
      n.online && el("button", { onclick: () => openNode(n.id) }, "設定"),
      !n.online && el("button", { onclick: () => send({ c: "forget", id: n.id }) }, "一覧から消す")));
}

function renderNodes() {
  const box = $("#nodes");
  const list = [...state.nodes].sort((a, b) => b.online - a.online || a.id.localeCompare(b.id));
  keep(box, [list.map(({ values, bright, ...n }) => [n, Object.keys(values)]), state.links.map((l) => [l.target, l.op, l.a.key])],
    () => list.length ? list.map(nodeCard) : [el("div", { className: "empty" },
      el("p", {}, "まだモジュールがありません。"),
      el("p", {}, "はじめての本体は「Bluetoothで設定」からWi-Fiを教えてあげると、ここに出てきます。"))],
    () => {
      for (const n of list) for (const [k, v] of Object.entries(n.values)) {
        const s = box.querySelector(`[data-val="${CSS.escape(`${n.id}/${k}`)}"]`);
        if (s) s.textContent = fmt(k, n.online ? v : null);
      }
    });
}

function render() {
  const on = state.nodes.filter((n) => n.online).length;
  $("#status").textContent = on ? `${on}台が動いています` : "モジュールを待っています";
  renderLinks();
  renderNodes();
}

// ---- つなぎ方をふやす -------------------------------------------------
const linkForm = $("#link-form");
for (const [v, o] of Object.entries(OPS)) linkForm.op.append(new Option(o.label, v));

const sourceOptions = (filter = () => true) => state.nodes.flatMap((n) => [...ROLES[n.role].keys, ...builtinOf(n)].filter((k) => filter(n, k)).map((k) => new Option(`${n.name} の ${KEYS[k].label}`, `${n.id}/${k}`)));
const split = (v) => { const i = v.lastIndexOf("/"); return { node: v.slice(0, i), key: v.slice(i + 1) }; };
function fill(select, options) {
  const old = select.value;
  select.replaceChildren(...options);
  if (options.some((o) => o.value === old)) select.value = old;
}
function syncLinkForm() {
  const two = OPS[linkForm.op.value].two, a = split(linkForm.a.value);
  $(".two", linkForm).hidden = !two;
  fill(linkForm.b, sourceOptions((n, k) => k === a.key && n.id !== a.node));
  linkForm.alert.hidden = !linkForm.cmp.value;
}
linkForm.onchange = syncLinkForm;
$("#link-open").onclick = () => {
  const outs = state.nodes.filter(canShow);
  if (!sourceOptions().length || !outs.length) return toast("先に、センサーと表示できるモジュールをつないでください");
  linkForm.reset();
  linkForm.op.value = "a-b";
  fill(linkForm.a, sourceOptions());
  fill(linkForm.target, [...outs].sort((a, b) => (b.role === "seg") - (a.role === "seg")).map((n) => new Option(n.name, n.id)));
  $(".error", linkForm).textContent = "";
  syncLinkForm();
  $("#link-dialog").showModal();
};
linkForm.onsubmit = (e) => {
  e.preventDefault();
  const f = linkForm, two = OPS[f.op.value].two;
  const error = two && !f.b.value ? "同じ種類の値を出しているモジュールが、もう1台いります" : f.cmp.value && f.alert.value === "" ? "お知らせの数字を入れてください" : "";
  $(".error", f).textContent = error;
  if (error) return;
  send({ c: "addLink", link: { op: f.op.value, a: split(f.a.value), b: two ? split(f.b.value) : null, target: f.target.value, alert: f.cmp.value ? { cmp: f.cmp.value, v: Number(f.alert.value) } : null } });
  $("#link-dialog").close();
};

$("#csv-every").onchange = (e) => ($("#csv").href = `/api/csv?every=${e.target.value}`);

// ---- モジュールの設定 -------------------------------------------------
const nodeForm = $("#node-form");
let editing = null;
function openNode(id) {
  const n = nodeOf(id);
  editing = { id, name: n.name, bright: n.bright, role: n.want, quiet: n.quiet };
  nodeForm.elements.name.value = n.name;
  nodeForm.bright.value = n.bright;
  nodeForm.quiet.checked = n.quiet;
  nodeForm.quiet.closest("label").hidden = !n.outs.includes("beep");
  nodeForm.role.value = n.want;
  $("#node-dialog").showModal();
}
nodeForm.onsubmit = (e) => {
  e.preventDefault();
  const f = nodeForm.elements, cmd = (c) => send({ c: "node", id: editing.id, cmd: c });
  if (f.name.value.trim() !== editing.name) cmd({ c: "name", name: f.name.value.trim() });
  if (Number(f.bright.value) !== editing.bright) cmd({ c: "bright", v: Number(f.bright.value) });
  if (f.quiet.checked !== editing.quiet) cmd({ c: "quiet", v: f.quiet.checked });
  if (f.role.value !== editing.role) cmd({ c: "role", role: f.role.value });
  $("#node-dialog").close();
};

// ---- Bluetooth --------------------------------------------------------
const ble = { mod: null };
const bleMsg = (t) => ($("#ble-msg").textContent = t);
$("#ble-role select").append(...[...nodeForm.role.options].map((o) => o.cloneNode(true)));

$("#ble-open").onclick = () => {
  const none = $("#ble-none"), ok = supported();
  $("#ble-find").hidden = !ok || !!ble.mod;
  none.hidden = ok;
  if (!ok) {
    const secure = `https://${location.hostname}:${state.setup?.httpsPort ?? 8443}/`;
    none.replaceChildren(
      ...(window.isSecureContext ? [] : [
        el("p", {}, "AndroidのChromeでは、暗号化されたページからBluetoothを使えます。警告が出たら「詳細設定」→「アクセスする」をえらんでください。"),
        el("p", {}, el("a", { href: secure }, secure))]),
      el("p", {}, "iPhoneのSafariとChromeはBluetoothに対応していません。App Storeの「Bluefy」で、このページを開いてください。"));
  }
  bleMsg("");
  $("#ble-dialog").showModal();
};

function showInfo(i) {
  ble.info = i;
  const wifi = i.wifi ? `Wi-Fi ${i.ssid} に接続中` : i.ssid ? `Wi-Fi ${i.ssid} につながっていません` : "Wi-Fiはまだ設定していません";
  const link = i.master ? `親機「${i.master}」とつながっています（表示は親機が決めます）` : i.server ? "サーバー接続中" : "サーバー未接続";
  $("#ble-info").textContent = `${i.name}（${ROLES[i.role]?.label ?? i.role}・${i.board}）　${wifi}　${link}${i.problem ? `　${i.problem}` : ""}`;
  $("#ble-master-row").hidden = i.board !== "Core2";
}

/** 本体の情報を読み直す。信頼を待つ証明書があれば、それも出す */
async function refreshBle() {
  const i = await ble.mod.info();
  ble.cert = i.why === "cert" ? await ble.mod.cert() : null;
  showInfo(i);
  const box = $("#ble-cert"), first = box.hidden && ble.cert?.sha;
  box.hidden = !ble.cert?.sha;
  for (const dd of document.querySelectorAll("#ble-cert dd")) dd.textContent = ble.cert?.[dd.dataset.f] || "（なし）";
  if (first) box.scrollIntoView({ block: "center" });
  $("#ble-quiet").checked = !!i.quiet;
  $("#ble-quiet-row").hidden = !i.outs.includes("beep");
  try { renderNets(await ble.mod.nets(), i); } catch { renderNets([], i); } // ペアリングを断ると読めない
}

function renderNets(nets, i) {
  $("#ble-nets").hidden = !nets.length;
  $("#ble-nets ul").replaceChildren(...nets.map(([ssid, uni, certs]) => el("li", {},
    el("span", {}, ssid, " ", el("small", {}, [i.wifi && i.ssid === ssid && "つながっています", uni && `大学用・信頼した証明書 ${certs}枚`].filter(Boolean).join("・"))),
    el("button", { type: "button", onclick: () => bleDo({ c: "forget", ssid }, `${ssid} を忘れました`) }, "忘れる"))));
}

/** 命令を送って、結果を文で知らせる */
async function bleDo(cmd, done) {
  try {
    bleMsg("送っています…");
    await ble.mod.send(cmd);
    bleMsg(done);
    if (ble.mod) await refreshBle();
    return true;
  } catch (e) {
    bleMsg(e.message);
    return false;
  }
}

$("#ble-connect").onclick = async (e) => {
  e.target.disabled = true;
  bleMsg("さがしています…");
  try {
    const m = await Module.find();
    ble.mod = m;
    let all = {};
    m.onvalues = (v) => ($("#ble-values").textContent = Object.entries((all = { ...all, ...v })).map(([k, x]) => `${KEYS[k].label} ${fmt(k, x)}${KEYS[k].unit}`).join("　"));
    m.onclose = () => {
      if (ble.mod !== m) return;
      ble.mod = null;
      $("#ble-panel").hidden = true;
      $("#ble-find").hidden = false;
      bleMsg("切断しました");
    };
    await refreshBle();
    const i = ble.info;
    $("#ble-values").textContent = "";
    // 何台も続けて設定しやすいよう、前に入れたWi-Fiの名前を出しておく(パスワードは保存しない)
    $("#ble-wifi").elements.ssid.value = i.ssid ? "" : localStorage.getItem("ssid") || "";
    wifiForm.uni.checked = false;
    wifiForm.uni.onchange();
    $("#ble-name").elements.name.value = i.name;
    $("#ble-role").elements.role.value = i.want;
    $("#ble-host").elements.host.value = i.host;
    $("#ble-bright").value = i.bright;
    $("#ble-find").hidden = true;
    $("#ble-panel").hidden = false;
    bleMsg("");
  } catch (err) {
    bleMsg(err.name === "NotFoundError" ? "モジュールがえらばれませんでした" : `つながりませんでした：${err.message}`);
  } finally {
    e.target.disabled = false;
  }
};

const onSubmit = (id, fn) => ($(id).onsubmit = (e) => { e.preventDefault(); fn(e.target.elements); });
/** Wi-Fiと一緒に「いま見ているこのサーバー」も本体に教える。家のサーバーなら空=自動でさがす */
const serverSetting = () => (state.setup?.key ? { host: location.origin, key: state.setup.key } : { host: "", key: "" });
const wifiForm = $("#ble-wifi").elements;
wifiForm.uni.onchange = () => {
  const on = wifiForm.uni.checked;
  $("#ble-uni").hidden = $("#ble-uni-more").hidden = !on;
  wifiForm.user.required = wifiForm.pass.required = on;
  if (on && !wifiForm.ssid.value) wifiForm.ssid.value = "eduroam";
};

/** サーバーにつながるか、人の操作が必要になるまで見守る */
async function waitOnline(seconds) {
  for (const end = Date.now() + seconds * 1000; ble.mod && Date.now() < end;) {
    await new Promise((r) => setTimeout(r, 1500));
    if (!ble.mod) return;
    try { await refreshBle(); } catch { return; }
    if (ble.info.server) return bleMsg("サーバーまでつながりました！");
    if (ble.info.why === "cert" && !ble.trusting) return bleMsg("大学のサーバーの証明書がとどきました。上の内容をたしかめてください");
    if (ble.info.why === "auth") return bleMsg("ログインできませんでした。ユーザーID・パスワード・認証方式をたしかめてください（まちがいをくり返さないよう、自動でのやり直しは間をあけます）");
  }
  if (ble.mod) bleMsg(ble.info.wifi ? "Wi-Fiにはつながりましたが、サーバーが見つかりません。サーバーが動いているか、同じWi-Fiかを確かめてください" : "Wi-Fiにつながりません。名前とパスワード、2.4GHzかどうかを確かめてください");
}

onSubmit("#ble-wifi", async (f) => {
  const uni = f.uni.checked ? { user: f.user.value.trim(), anon: f.anon.value.trim(), eap: f.eap.value } : {};
  if (!(await bleDo({ c: "wifi", ssid: f.ssid.value, pass: f.pass.value, ...uni, ...serverSetting() }, "送りました。Wi-Fiにつながるのを待っています…"))) return;
  localStorage.setItem("ssid", f.ssid.value);
  await waitOnline(f.uni.checked ? 120 : 20);
});
$("#ble-trust").onclick = async (e) => {
  const sha = ble.cert?.sha;
  e.target.disabled = ble.trusting = true;
  try {
    if (!(await bleDo({ c: "trust", sha }, "30秒以内に、本体のボタンを1回押してください（Core2は画面の左下）"))) return;
    for (const end = Date.now() + 31000; ble.mod && Date.now() < end;) {
      await new Promise((r) => setTimeout(r, 1000));
      if (!ble.mod) return;
      try { await refreshBle(); } catch { return; }
      if (ble.info.why !== "cert") {
        bleMsg("信頼しました。つながるのを待っています…");
        ble.trusting = false;
        return await waitOnline(120);
      }
    }
    if (ble.mod) bleMsg("時間切れです。もう一度「信頼する」を押してください");
  } finally {
    e.target.disabled = ble.trusting = false;
  }
};
onSubmit("#ble-name", (f) => bleDo({ c: "name", name: f.name.value.trim() }, "名前を変えました"));
onSubmit("#ble-role", (f) => bleDo({ c: "role", role: f.role.value }, "種類を変えました。本体が起動し直します"));
onSubmit("#ble-host", (f) => bleDo({ c: "server", host: f.host.value.trim(), key: state.setup?.key ?? "" }, "サーバーの住所を変えました"));
$("#ble-quiet").onchange = (e) => bleDo({ c: "quiet", v: e.target.checked }, e.target.checked ? "音を鳴らさないようにしました" : "音を鳴らすようにしました");
$("#ble-bright").onchange = (e) => bleDo({ c: "bright", v: Number(e.target.value) }, "明るさを変えました");
$("#ble-identify").onclick = () => bleDo({ c: "identify" }, "光っているのが、つないでいるモジュールです");
$("#ble-leave").onclick = () => ble.mod?.close();
// Core2だけ: 本体の画面でモジュールをまとめる「親機モード」にする。もどすときはCore2の「せってい」から
$("#ble-master").onclick = () => bleDo({ c: "mode", v: "master" }, "親機モードにしました。Core2が起動し直します");

for (const b of document.querySelectorAll("[data-close]")) b.onclick = () => b.closest("dialog").close();

start();
