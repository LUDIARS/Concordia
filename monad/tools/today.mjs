// Domain: declarative-ui
// 今ある画面 (React の web/ と、C++ が返す HTML) と、宣言のシーンの対応。today/*.json に手で書き、数え落としが無いかを、道・メニュー・ページのファイル・設定の節・C++ の HTML の口の 5 つから照らす。
//   today/<まとまり>.json: { "routes": {"/inbox": ["inbox"]}, "files": {"Inbox.tsx": ["inbox"]}, "sections": {"all": ["settings"]}, "html": {"native/src/…cpp": ["loops"]}, "without": {"/login": "作らない訳"}, "notes": {"/inbox": "今と違う所"} }
// 鍵は、どれかの欄に 1 回だけ書く。シーンにしない物は without に訳を書く。
import { existsSync, readFileSync, readdirSync } from "node:fs";
import { join } from "node:path";
import { ROOT } from "./load.mjs";

const KINDS = { routes: "画面の道", files: "ページのファイル", sections: "設定の中の節", html: "C++ が返す HTML" };
const walk = (folder, good) => readdirSync(folder, { withFileTypes: true }).flatMap((one) => (one.isDirectory() ? walk(join(folder, one.name), good) : good(one.name) ? [join(folder, one.name)] : []));

function found(repo) {
  const out = { routes: new Set(), files: new Set(), sections: new Set(), html: new Set() };
  const web = join(repo, "web/src");
  if (existsSync(web)) {
    const app = readFileSync(join(web, "App.tsx"), "utf8");
    for (const [, path] of app.matchAll(/<Route path="([^"]+)"/g)) out.routes.add(path);
    for (const [, path] of app.matchAll(/\bto: "([^"]+)"/g)) out.routes.add(path);
    for (const file of readdirSync(join(web, "pages"))) if (/\.tsx$/.test(file) && !file.includes(".test.")) out.files.add(file);
    for (const [, id] of readFileSync(join(web, "pages/Settings.tsx"), "utf8").matchAll(/^ {4}id: "([^"]+)"/gm)) out.sections.add(id);
  }
  for (const path of walk(join(repo, "native/src"), (name) => name.endsWith(".cpp"))) if (/"text\/html(; charset=[\w-]+)?"/.test(readFileSync(path, "utf8"))) out.html.add(path.slice(repo.length).replaceAll("\\", "/").replace(/^\//, ""));
  return out;
}

export function today(loaded, scenes) {
  const wrong = [], rows = [], real = found(join(ROOT, "..")), folder = join(ROOT, "today"), names = new Set(loaded.declarations.filter((one) => one.kind === "scene").map((one) => one.name)), shown = new Set();
  const seen = new Map();
  for (const file of existsSync(folder) ? readdirSync(folder).filter((name) => name.endsWith(".json")).sort() : []) {
    const one = JSON.parse(readFileSync(join(folder, file), "utf8"));
    for (const key of Object.keys(one)) if (![...Object.keys(KINDS), "without", "notes"].includes(key)) wrong.push(`today/${file}: 知らない項目 ${key}`);
    for (const [kind, table] of [...Object.keys(KINDS).map((kind) => [kind, one[kind] ?? {}]), ["without", one.without ?? {}]]) for (const [key, to] of Object.entries(table)) {
      if (seen.has(key)) wrong.push(`today/${file}: ${key} が 2 回ある`);
      const is = kind === "without" ? Object.keys(KINDS).find((each) => real[each].has(key)) : kind;
      if (!is || !real[is].has(key)) { wrong.push(`today/${file}: ${key} は、今は無い画面`); continue; }
      seen.set(key, is);
      if (kind !== "without") for (const scene of to) { if (!names.has(scene)) wrong.push(`today/${file}: ${key} のシーン ${scene} が無い`); shown.add(scene); }
      rows.push({ kind: is, key, scenes: kind === "without" ? [] : to, why: kind === "without" ? to : one.notes?.[key] ?? "" });
    }
  }
  for (const [kind, label] of Object.entries(KINDS)) for (const key of real[kind]) if (!seen.has(key)) wrong.push(`today: ${label} ${key} が、対応表に無い`);
  return { wrong, rows, fresh: [...names].filter((name) => !shown.has(name)).sort() };
}

export function todayMarkdown({ rows, fresh }, scenes) {
  const state = new Map(scenes.map((one) => { const all = [...one.reads, ...one.acts], none = all.filter((entry) => entry.planned); return [one.scene, !none.length ? "動く" : none.length === all.length ? "口が無い" : `一部 (口が無い物 ${none.length}/${all.length})`]; }));
  const out = ["# 今ある画面との対応", "", "<!-- monad/today/*.json から node monad/tools/build.mjs が作る。手で直さない -->", "",
    "今ある画面の全部と、宣言のシーンの対応。「動く」は、使う操作の全部が C++ の Cc にある物。「口が無い」は、宣言と IN/OUT だけがあり、C++ の Cc ではまだ動かない物。", ""];
  for (const [kind, label] of Object.entries(KINDS)) {
    const mine = rows.filter((one) => one.kind === kind).sort((a, b) => (a.key < b.key ? -1 : 1));
    if (!mine.length) continue;
    out.push(`## ${label} (${mine.length})`, "", "| 今の画面 | シーン | C++ の Cc で | 注 |", "|---|---|---|---|");
    for (const one of mine) out.push(`| \`${one.key}\` | ${one.scenes.length ? one.scenes.map((name) => `[\`${name}\`](io/${name}.md)`).join(" ") : "作らない"} | ${[...new Set(one.scenes.map((name) => state.get(name)))].join("、")} | ${one.why.replaceAll("|", "\\|")} |`);
    out.push("");
  }
  if (fresh.length) out.push("## 今ある画面に無いシーン", "", ...fresh.map((name) => `- [\`${name}\`](io/${name}.md)`), "");
  return out.join("\n");
}
