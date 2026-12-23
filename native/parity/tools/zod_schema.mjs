// http/zod_schema (zod v3 の型の写し) の期待値を、本物の zod で書き出す (計画の決定 52)。
//   ZOD_DIR=<zod 3 を入れた node_modules/zod> node native/parity/tools/zod_schema.mjs > native/parity/fixtures/zod_schema.json
// ほかの道具と違って zod のパッケージが要る (文言と issues の形そのものを確かめるため)。TS 版の package.json と同じ zod v3 を使う。
import { pathToFileURL } from "node:url";

if (!process.env.ZOD_DIR) throw new Error("ZOD_DIR is required");
const { z } = await import(pathToFileURL(`${process.env.ZOD_DIR}/index.js`).href);

// 名前は native/tests/zod_schema_test.cpp の組み立てと対
const schemas = {
  string: z.string().trim().min(2).max(5),
  length: z.string().length(3),
  regex: z.string().regex(/^[a-z]+$/).max(4),
  regex_message: z.string().regex(/^[a-z]+$/, "lowercase only"),
  url: z.string().url().max(20),
  integer: z.number().int().min(1).max(10),
  positive: z.number().positive(),
  nonnegative: z.number().nonnegative().max(1.5),
  boolean: z.boolean(),
  literal: z.literal("on"),
  enum: z.enum(["a", "b"]),
  array: z.array(z.string().max(2)).min(1).max(2),
  record: z.record(z.number()),
  updates: z.object({ updates: z.record(z.unknown()).refine((v) => Object.keys(v).length > 0, { message: "updates must not be empty" }) }),
  object: z.object({ name: z.string().min(1), age: z.number().int().optional(), tag: z.string().max(3).nullable().optional(), on: z.boolean().default(true) }),
  strict: z.object({ name: z.string().min(1), n: z.number().optional() }).strict(),
  passthrough: z.object({ name: z.string() }).passthrough(),
  nested: z.object({ entries: z.array(z.object({ id: z.string().max(3), kind: z.enum(["x", "y"]) }).strict()).max(2) }).strict(),
  refined: z.object({ a: z.string().max(3), b: z.string() }).refine((v) => v.a === v.b, { message: "a and b must match", path: ["b"] }),
  union: z.union([z.string().max(2), z.number().int(), z.object({ k: z.literal(1) })]),
  discriminated: z.discriminatedUnion("type", [z.object({ type: z.literal("s"), v: z.string() }), z.object({ type: z.literal("n"), v: z.number() }).strict()]),
};
const scalars = [undefined, null, true, false, 0, 1, 1.5, 11, -1, 2, "", " ", "a", "ab", " abc ", "abcdef", "ABC", "on", "👨👨", "https://e.x/", "http://example.com/long/path", "nope://", "x y", [], {}, ["a"], ["abc", 1], ["a", "b", "c"]];
const objects = [{ name: "" }, { name: "n" }, { name: "n", age: 1.5 }, { name: 1, age: "x", tag: "long!", on: 0 }, { name: "n", tag: null, extra: 1, more: 2 }, { name: "", n: "1", zz: 1, yy: 2 }, { n: 1 },
  { updates: {} }, { updates: null }, { updates: { a: 1, b: null } }, { updates: [1] }, { a: 1, b: "x" }, { a: "abcd", b: "x" }, { a: "ab", b: "ab" }, { a: "a", b: "b" }, { x: 1, y: "2" }, { k: 1 }, { k: 2 },
  { entries: [] }, { entries: [{ id: "abcd", kind: "z" }, { id: "a", kind: "x", w: 1 }, 3] }, { entries: [{ id: "a", kind: "y" }], other: true },
  { type: "s", v: "x" }, { type: "s" }, { type: "n", v: 1, w: 2 }, { type: "q" }, { v: 1 }, { type: 3 }];
const inputs = [...scalars, ...objects];
const cases = Object.entries(schemas).map(([name, schema]) => ({
  name,
  results: inputs.map((input) => {
    const r = schema.safeParse(input);
    return r.success ? { value: r.data ?? null } : { message: r.error.message, flatten: r.error.flatten() };
  }),
}));
process.stdout.write(`${JSON.stringify({ inputs: inputs.map((v) => (v === undefined ? { undefined: true } : { value: v })), cases })}\n`);
