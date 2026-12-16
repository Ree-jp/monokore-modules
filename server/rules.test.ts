import { expect, test } from "bun:test";
import { segText } from "./public/meta.js";
import { climateDiff, linkItem, linkValue, makeLink, rawValue, type Source } from "./rules";

const data: Record<string, number | null> = { "in/temp": 25.3, "out/temp": 18.1, "in/hum": 40, "out/hum": 55, "dead/temp": null };
const get = (s: Source) => data[`${s.node}/${s.key}`] ?? null;
const src = (node: string, key = "temp") => ({ node, key });
const link = (x: object) => makeLink({ a: src("in"), b: src("out"), op: "a-b", target: "seg", ...x }, "x");

test("2つの温度の差を出す", () => {
  expect(linkValue(link({}), get)).toBeCloseTo(7.2);
  expect(linkItem(link({}), get)).toEqual({ v: 7.2, p: 0.72, l: "おんどの差", u: "℃", s: "C", d: 1, a: false });
});

test("ひき算はマイナスになり、ちがいはならない", () => {
  const hum = { a: src("in", "hum"), b: src("out", "hum") };
  expect(linkValue(link(hum), get)).toBe(-15);
  expect(linkValue(link({ ...hum, op: "abs" }), get)).toBe(15);
});

test("平均・最大・最小・そのまま", () => {
  expect(linkValue(link({ op: "avg" }), get)).toBeCloseTo(21.7);
  expect(linkValue(link({ op: "max" }), get)).toBe(25.3);
  expect(linkValue(link({ op: "min" }), get)).toBe(18.1);
  expect(linkValue(link({ op: "a", b: null }), get)).toBe(25.3);
});

test("片方でもつながっていなければ値を出さない", () => {
  for (const op of ["a-b", "abs", "avg", "max", "min"]) {
    const item = linkItem(link({ op, b: src("dead"), alert: { cmp: "<", v: 100 } }), get);
    expect([item.v, item.p, item.a]).toEqual([null, null, false]);
  }
});

test("ゼロあわせ", () => {
  for (const op of ["a-b", "abs"]) {
    const l = link({ op });
    l.offset = rawValue(l, get)!;
    expect(linkValue(l, get)).toBeCloseTo(0);
  }
  // マイナス側の差でも、ゼロあわせしたあとの「ちがい」は正しく0になる
  const l = link({ op: "abs", a: src("in", "hum"), b: src("out", "hum") });
  l.offset = rawValue(l, get)!;
  expect(linkValue(l, get)).toBe(0);
});

test("お知らせ", () => {
  expect(linkItem(link({ alert: { cmp: ">", v: 5 } }), get).a).toBe(true);
  expect(linkItem(link({ alert: { cmp: "<", v: 5 } }), get).a).toBe(false);
});

test("おかしな入力はことわる", () => {
  for (const bad of [{ op: "constructor" }, { a: src("in", "nope") }, { a: src("in", "toString") }, { b: src("out", "hum") }, { b: null }, { b: src("in") }, { target: "" }, { alert: { cmp: ">", v: "5" } }])
    expect(() => link(bad)).toThrow();
});

test("温度と湿度の差のセット", () => {
  let i = 0;
  const ls = climateDiff("in", "out", "seg", () => String(i++));
  expect(ls.map((l) => linkItem(l, get).l)).toEqual(["おんどの差", "しつどの差"]);
  expect(ls.every((l) => l.target === "seg")).toBe(true);
});

test("7セグの文字はマイコン側と同じ", () => {
  const cases: [number | null, number, string, string][] = [
    [3.2, 1, "C", " 3.2C"], [-3.2, 1, "C", "-3.2C"], [-12.3, 1, "C", "-12C"], [-0.04, 1, "C", " 0.0C"], [99.96, 1, "C", "100C"],
    [12, 0, "H", " 12H"], [1013.2, 1, "", "1013"], [1.234, 2, "", " 1.23"], [12345, 0, "", " Hi "], [-12345, 1, "C", " Lo "], [null, 1, "C", "----"],
  ];
  for (const [v, d, u, want] of cases) expect(segText(v, d, u)).toBe(want);
});
