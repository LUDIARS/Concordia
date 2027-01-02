// Domain: declarative-ui
// 本物の Cc の答えが、interface/answers に書いた形に合うか。まとまりごとに 1 つの Cc を動かし、見本の行を入れてから、画面の口を通して読み、行う。
//   node monad/tests/answers.mjs --concordia <concordia> --group <base|control|review|talk|org|settings> [--more]
// --more は、答えにあって形に書いていない項目も出す (知らせるだけ)。
// まとまりごとの見本は answers/<名前>.mjs:
//   env      足す設定 { 名前: 値 か (cc) => 値 }
//   seed(cc) 見本を入れる。cc.dbPath に node:sqlite で直に書くか、cc.call で今ある口を呼ぶ
//   reads    { 操作: 入力 か [入力, …] か (cc) => 入力 }。必須の入力が無い操作は省ける
//   acts     [[操作, 入力 か (cc) => 入力, 断りの語?], …]。上から順に行う。断りの語を書けば、その語で断られることを見る
//   closed   { 操作: 訳 }  この試験では確かめられない操作 (外のサービスが要るなど)
//   unseen   { "操作 答えの道": 訳 }  中身のある行まで確かめられない並び
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { load, ROOT } from "../tools/load.mjs";
import { compare } from "../tools/shapes.mjs";
import { Cc, program } from "./cc.mjs";

const group = process.argv[process.argv.indexOf("--group") + 1], loud = process.argv.includes("--more");
const { operations } = load(), mine = Object.keys(JSON.parse(readFileSync(join(ROOT, "interface/answers", `${group}.json`), "utf8")));
const { env = {}, seed = () => {}, reads = {}, acts = [], closed = {}, unseen = {} } = await import(`./answers/${group}.mjs`);
const wrong = [], seen = new Map();
// 並びの中身を 1 件でも見たかを覚える
function look(op, shape, one, at = "") {
  if (one === undefined || one === null) return;
  if (Array.isArray(one)) { const key = `${op} ${at}[]`; seen.set(key, (seen.get(key) ?? 0) + one.length); one.forEach((each) => look(op, shape.items ?? {}, each, `${at}[]`)); return; }
  if (typeof one === "object") for (const [name, each] of Object.entries(shape.properties ?? {})) look(op, each, one[name], at ? `${at}.${name}` : name);
}
function lists(op, shape, at = "", out = []) {
  if (shape.items) { out.push(`${op} ${at}[]`); lists(op, shape.items, `${at}[]`, out); }
  for (const [name, each] of Object.entries(shape.properties ?? {})) lists(op, each, at ? `${at}.${name}` : name, out);
  return out;
}
function check(op, body) {
  const shape = operations[op].output, told = compare(shape, body);
  wrong.push(...told.wrong.slice(0, 8).map((line) => `${op} ${line}`));
  look(op, shape, body);
  if (loud && told.more.size) console.log(`  形に無い項目 ${op}: ${[...told.more].join(" ")}`);
}

const cc = new Cc(program()), tried = new Set();
try {
  await cc.open(env);
  await seed(cc);
  const inputs = (one) => [typeof one === "function" ? one(cc) : one].flat();
  for (const op of mine.filter((name) => operations[name].level === "read" && !closed[name])) {
    const need = operations[op].input.required ?? [];
    if (!reads[op] && need.length) { wrong.push(`${op}: 読む時の入力 (${need.join("、")}) の見本が無い`); continue; }
    tried.add(op);
    for (const input of inputs(reads[op] ?? {})) {
      const told = await cc.read(op, input);
      if (told.state !== "changed") wrong.push(`${op} ${JSON.stringify(input)}: 読めない (${told.status} ${told.error} ${told.message ?? ""})`); else check(op, told.data);
    }
  }
  for (const [op, input, refusal] of acts) {
    assert.ok(mine.includes(op), `${op} は answers/${group}.json に無い`);
    tried.add(op);
    const [given] = inputs(input ?? {}), told = await cc.act(op, given), good = told.status >= 200 && told.status < 300;
    if (refusal) { if (good || told.body.error !== refusal) wrong.push(`${op} ${JSON.stringify(given)}: ${refusal} で断るはずが ${told.status} ${JSON.stringify(told.body).slice(0, 200)}`); else if (!operations[op].errors.includes(refusal)) wrong.push(`${op}: 断り ${refusal} を errors に書く`); } else if (!good) wrong.push(`${op} ${JSON.stringify(given)}: 行えない (${told.status} ${JSON.stringify(told.body).slice(0, 200)})`); else check(op, told.body);
  }
  for (const op of mine) if (!tried.has(op) && !closed[op]) wrong.push(`${op}: 1 度も確かめていない。acts に足すか、closed に訳を書く`);
  for (const op of mine.filter((name) => operations[name].level === "read" && !closed[name])) for (const key of lists(op, operations[op].output)) if (!seen.get(key) && !unseen[key]) wrong.push(`${key}: 中身のある行を見ていない。seed に足すか、unseen に訳を書く`);
  for (const key of Object.keys(unseen)) if (seen.get(key)) wrong.push(`${key}: 中身を見られた。unseen から消す`);
  for (const line of [...new Set(wrong)]) console.log(`違う: ${line}`);
  console.log(`${group}: ${mine.length} 操作のうち ${tried.size} を本物の Cc で確かめた。確かめていない物 ${Object.keys(closed).length}、中身を見ていない並び ${Object.keys(unseen).length}`);
  if (wrong.length && process.env.CC_UI_LOG) console.log(cc.said);
} finally {
  await cc.close();
}
process.exitCode = wrong.length ? 1 : 0;
