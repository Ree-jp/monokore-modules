// 値と役割の名前・単位。サーバーと画面の両方で使う。
// firmware/lib/mkcore/mkcore.cpp の KEYS と同じキーにそろえること。
//   seg: 7セグの右端に出す文字 / range: 色やバーの範囲 / diff: 「差」のときの範囲
export const KEYS = {
  temp: { label: "おんど", unit: "℃", seg: "C", dec: 1, range: [10, 40], diff: [0, 10] },
  hum: { label: "しつど", unit: "%", seg: "H", dec: 0, range: [20, 90], diff: [0, 30] },
  pres: { label: "きあつ", unit: "hPa", seg: "", dec: 1, range: [980, 1040], diff: [0, 5] },
  dist: { label: "きょり", unit: "cm", seg: "", dec: 1, range: [0, 200], diff: [0, 100] },
  lux: { label: "あかるさ", unit: "lx", seg: "", dec: 0, range: [0, 1000], diff: [0, 500] },
  pir: { label: "ひと", unit: "", seg: "", dec: 0, range: [0, 1], diff: [0, 1], bool: ["いない", "いる"] },
  mot: { label: "うごき", unit: "", seg: "", dec: 0, range: [0, 1], diff: [0, 1], bool: ["なし", "あり"] },
  mag: { label: "じしゃく", unit: "", seg: "", dec: 0, range: [0, 1], diff: [0, 1], bool: ["なし", "あり"] },
  snd: { label: "おと", unit: "", seg: "", dec: 0, range: [0, 100], diff: [0, 50] },
  acc: { label: "ゆれ", unit: "G", seg: "", dec: 2, range: [1, 4], diff: [0, 3] },
  wt: { label: "おもさ", unit: "g", seg: "", dec: 1, range: [0, 1000], diff: [0, 500] },
  tilt: { label: "かたむき", unit: "°", seg: "", dec: 0, range: [0, 180], diff: [0, 90] },
  bat: { label: "でんち", unit: "%", seg: "", dec: 0, range: [0, 100], diff: [0, 50] },
  chip: { label: "本体のおんど", unit: "℃", seg: "C", dec: 0, range: [20, 80], diff: [0, 20] },
  rssi: { label: "でんぱ", unit: "dBm", seg: "", dec: 0, range: [-90, -40], diff: [0, 30] },
};

/** センサーをつないでいても、マイコン本体だけで分かる値 */
export const BUILTIN = ["acc", "tilt", "bat", "chip", "rssi"];
/** そのモジュールでいま使える値。本体の値は、あるものだけ */
export const builtinOf = (n) => BUILTIN.filter((k) => k in n.values && !ROLES[n.role].keys.includes(k));

export const ROLES = {
  env: { label: "温湿度・気圧", keys: ["temp", "hum", "pres"] },
  tof: { label: "距離", keys: ["dist"] },
  tmos: { label: "人感", keys: ["pir", "mot"] },
  light: { label: "明るさ", keys: ["lux"] },
  scale: { label: "重さ", keys: ["wt"] },
  hall: { label: "磁石", keys: ["mag"] },
  mic: { label: "音", keys: ["snd"] },
  imu: { label: "ゆれ（内蔵）", keys: ["acc"] },
  seg: { label: "7セグ表示", keys: [] },
  display: { label: "画面だけ", keys: [] },
  none: { label: "センサーなし", keys: [] },
};

export const OPS = {
  a: { label: "そのまま", two: false, name: (l) => l },
  "a-b": { label: "ひき算（A − B）", two: true, name: (l) => `${l}の差` },
  abs: { label: "ちがいの大きさ（いつもプラス）", two: true, name: (l) => `${l}のちがい` },
  avg: { label: "へいきん", two: true, name: (l) => `${l}のへいきん` },
  max: { label: "大きいほう", two: true, name: (l) => `${l}の大きいほう` },
  min: { label: "小さいほう", two: true, name: (l) => `${l}の小さいほう` },
};

export const isDiff = (op) => op === "a-b" || op === "abs";

/** 数値を画面用の文字にする。0/1の値は「あり/なし」にする */
export function fmt(key, v, op = "a") {
  if (v === null || v === undefined) return "--";
  const k = KEYS[key];
  if (k.bool && op === "a") return k.bool[v >= 0.5 ? 1 : 0];
  const s = v.toFixed(k.dec);
  return /^-[0.]+$/.test(s) ? s.slice(1) : s;
}

/** 7セグの4桁に出る文字。firmware の segText と同じ動き */
export function segText(v, dec, unit) {
  if (v === null || v === undefined) return "----";
  for (const u of unit ? [unit, ""] : [""]) {
    const room = u ? 3 : 4;
    for (let d = Math.min(dec, 3); d >= 0; d--) {
      let s = v.toFixed(d);
      if (/^-[0.]+$/.test(s)) s = s.slice(1);
      const cells = s.replace(".", "").length;
      if (cells <= room) return " ".repeat(room - cells) + s + u;
    }
  }
  return v > 0 ? " Hi " : " Lo ";
}
