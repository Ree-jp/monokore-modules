// 値の名前・単位は firmware/lib/mkcore/mkcore.cpp にも同じ表がある(Core2の親機モードが使う)。ずれていないか確かめる
import { expect, test } from "bun:test";
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { KEYS, OPS } from "./public/meta.js";

const src = readFileSync(join(import.meta.dir, "../firmware/lib/mkcore/mkcore.cpp"), "utf8");
const str = (s: string) => (s === "nullptr" ? null : JSON.parse(s));

test("値の表がファームと同じ", () => {
  const rows = [...src.matchAll(/^\s*\{("\w+"), ("[^"]*"), ("[^"]*"), (0|'\w'), (\d), ([-\d.]+), ([-\d.]+), ([-\d.]+), ([-\d.]+), (nullptr|"[^"]*"), (nullptr|"[^"]*")\},$/gm)];
  const fw = Object.fromEntries(rows.map((m) => {
    const [, key, label, unit, seg, dec, lo, hi, dlo, dhi, off, on] = m;
    const k: any = { label: str(label), unit: str(unit), seg: seg === "0" ? "" : seg[1], dec: +dec, range: [+lo, +hi], diff: [+dlo, +dhi] };
    if (off !== "nullptr") k.bool = [str(off), str(on)];
    return [str(key), k];
  }));
  expect(fw).toEqual(KEYS as any);
});

test("計算のしかたがファームと同じ", () => {
  const rows = [...src.matchAll(/^\s*\{("[^"]+"), ("[^"]+"), (true|false), ("[^"]*")\},$/gm)];
  expect(rows.map((m) => [str(m[1]), str(m[2]), m[3] === "true"])).toEqual(Object.entries(OPS).map(([code, o]) => [code, o.label, o.two]));
  for (const m of rows) expect((OPS as any)[str(m[1])].name("X")).toBe("X" + str(m[4]));
});
