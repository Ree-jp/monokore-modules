// 「つなぎ方」の計算。通信やファイルには触らないので、そのままテストできる。
import { KEYS, OPS, isDiff } from "./public/meta.js";

export type Source = { node: string; key: string };
export type Link = {
  id: string;
  a: Source;
  b: Source | null;
  op: string;
  target: string;
  offset: number; // ゼロあわせで引く値
  lo: number; // 色やバーの範囲
  hi: number;
  alert: { cmp: ">" | "<"; v: number } | null;
};
/** 使える値がないとき(未接続・はかれない)は null を返す関数 */
export type Lookup = (s: Source) => number | null;

const num = (v: unknown, fallback: number) => (typeof v === "number" && Number.isFinite(v) ? v : fallback);

function source(x: any): Source {
  if (typeof x?.node !== "string" || !x.node || !Object.hasOwn(KEYS, x?.key)) throw new Error("センサーをえらんでください");
  return { node: x.node.slice(0, 40), key: x.key };
}

/** 画面から届いた内容を確かめて、足りないところをうめる */
export function makeLink(x: any, id: string): Link {
  if (!Object.hasOwn(OPS, x?.op)) throw new Error("計算のしかたをえらんでください");
  if (typeof x.target !== "string" || !x.target) throw new Error("出す場所をえらんでください");
  const op: string = x.op;
  const a = source(x.a);
  const b = (OPS as any)[op].two ? source(x.b) : null;
  if (b && b.key !== a.key) throw new Error("同じ種類の値どうしをえらんでください");
  if (b && b.node === a.node) throw new Error("ちがうモジュールを2つえらんでください");
  const k = (KEYS as any)[a.key];
  const [lo, hi] = isDiff(op) ? k.diff : k.range;
  let alert: Link["alert"] = null;
  if (x.alert) {
    if (!(x.alert.cmp === ">" || x.alert.cmp === "<") || !Number.isFinite(x.alert.v)) throw new Error("お知らせの数字を入れてください");
    alert = { cmp: x.alert.cmp, v: x.alert.v };
  }
  return { id, a, b, op, target: x.target.slice(0, 40), offset: num(x.offset, 0), lo: num(x.lo, lo), hi: num(x.hi, hi), alert };
}

/** ゼロあわせをする前の値 */
export function rawValue(l: Link, get: Lookup): number | null {
  const a = get(l.a);
  if (a === null) return null;
  if (!l.b) return a;
  const b = get(l.b);
  if (b === null) return null;
  switch (l.op) {
    case "a-b": return a - b;
    case "abs": return a - b; // 絶対値はゼロあわせのあとでとる
    case "avg": return (a + b) / 2;
    case "max": return Math.max(a, b);
    case "min": return Math.min(a, b);
    default: return null;
  }
}

export function linkValue(l: Link, get: Lookup): number | null {
  const raw = rawValue(l, get);
  if (raw === null) return null;
  const v = raw - l.offset;
  return l.op === "abs" ? Math.abs(v) : v;
}

/** モジュールに送る表示内容。v=値 p=0〜1の位置 l=名前 u=単位 s=7セグの単位 d=小数 a=お知らせ */
export function linkItem(l: Link, get: Lookup) {
  const k = (KEYS as any)[l.a.key];
  const v = linkValue(l, get);
  const span = l.hi - l.lo;
  const p = v === null ? null : span === 0 ? (v >= l.hi ? 1 : 0) : Math.min(1, Math.max(0, (v - l.lo) / span));
  return {
    v: v === null ? null : +v.toFixed(3),
    p: p === null ? null : +p.toFixed(3),
    l: (OPS as any)[l.op].name(k.label) as string,
    u: k.unit as string,
    s: k.seg as string,
    d: k.dec as number,
    a: v !== null && l.alert !== null && (l.alert.cmp === ">" ? v > l.alert.v : v < l.alert.v),
  };
}

/** 温湿度モジュール2つと7セグがそろったら作る「おんどの差」「しつどの差」 */
export function climateDiff(a: string, b: string, target: string, id: () => string): Link[] {
  return ["temp", "hum"].map((key) => makeLink({ a: { node: a, key }, b: { node: b, key }, op: "a-b", target }, id()));
}
