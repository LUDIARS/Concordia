// Domain: declarative-ui
// monad/ の中身を読む。操作は、C++ の操作の表から作った一覧 (interface/concordia.operations.json) と、C++ にまだ口の無い物 (interface/planned/) を合わせて 1 つにする。
import { readFileSync, readdirSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { expand, expandInput } from "./shapes.mjs";

export const ROOT = fileURLToPath(new URL("..", import.meta.url));
const json = (path) => { try { return JSON.parse(readFileSync(path, "utf8")); } catch (error) { throw new Error(`${path}: ${error.message}`); } };
const files = (folder) => readdirSync(folder).filter((name) => name.endsWith(".json")).sort().map((name) => [name, json(join(folder, name))]);

export function load(root = ROOT) {
  const wrong = [];
  const listed = json(join(root, "interface/concordia.operations.json"));
  const declarations = files(join(root, "screens")).map(([, one]) => one);
  // 名前 → { level, about, input, output, errors, planned?: { route, why } }
  const operations = Object.fromEntries(Object.entries(listed.operations).map(([name, one]) => [name, { ...one, errors: [] }]));
  for (const [file, group] of files(join(root, "interface/answers"))) for (const [name, one] of Object.entries(group)) {
    const where = `answers/${file} ${name}`, target = operations[name];
    if (!target) { wrong.push(`${where}: 操作の表に無い`); continue; }
    if (target.output) { wrong.push(`${where}: 2 か所に書いてある`); continue; }
    for (const key of Object.keys(one)) if (!["output", "errors", "note"].includes(key)) wrong.push(`${where}: 知らない項目 ${key}`);
    try { Object.assign(target, { output: expand(one.output, "答え"), errors: one.errors ?? [], note: one.note }); } catch (error) { wrong.push(`${where}: ${error.message}`); }
  }
  const planned = {};
  for (const [file, group] of files(join(root, "interface/planned"))) for (const [name, one] of Object.entries(group)) {
    const where = `planned/${file} ${name}`;
    if (listed.operations[name]) { wrong.push(`${where}: C++ に口ができている。answers へ移す`); continue; }
    if (planned[name]) { wrong.push(`${where}: 2 か所に書いてある`); continue; }
    for (const key of Object.keys(one)) if (!["level", "about", "input", "output", "errors", "route", "why", "note"].includes(key)) wrong.push(`${where}: 知らない項目 ${key}`);
    for (const key of ["level", "about", "output", "route", "why"]) if (!one[key]) wrong.push(`${where}: ${key} が無い`);
    try { planned[name] = { level: one.level, about: one.about, input: expandInput(one.input, "入力"), output: expand(one.output ?? {}, "答え"), errors: one.errors ?? [], note: one.note, planned: { route: one.route, why: one.why } }; } catch (error) { wrong.push(`${where}: ${error.message}`); }
  }
  return { root, wrong, listed, declarations, operations: { ...operations, ...planned }, planned };
}

// レンダラと検査に渡す、操作の一覧の形。口の無い物も、名前と入力は同じに見せる
export const forRenderer = (loaded, operations = loaded.operations) => ({ ...loaded.listed, operations: Object.fromEntries(Object.entries(operations).map(([name, { level, about, input }]) => [name, { level, about, input }])) });
