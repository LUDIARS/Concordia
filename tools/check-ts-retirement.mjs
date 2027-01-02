#!/usr/bin/env node
/**
 * TS 版 (`src/`) は 2027-01-02 の決定で廃止・撤廃対象。本体の正本は native (C++)。
 * 新規機能を TS へ足して二重運用を延ばさないため、src 配下の .ts ファイル数と
 * 行数を baseline 以下に保つ ratchet。消したら `--update` で baseline も下げる。
 * 例外で増やす場合は baseline を上げ、その理由を PR 本文に書く。
 * 計画と残件は spec/plan/2026-12-14-cpp-rewrite.md §8。
 */
import { readdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { join } from "node:path";

const ROOT = fileURLToPath(new URL("../", import.meta.url));
const SRC = join(ROOT, "src");
const BASELINE = join(ROOT, "tools", "ts-retirement-baseline.json");

function collect(dir) {
  const found = [];
  for (const entry of readdirSync(dir)) {
    const full = join(dir, entry);
    if (statSync(full).isDirectory()) found.push(...collect(full));
    else if (/[.]tsx?$/.test(entry)) found.push(full);
  }
  return found;
}

const files = collect(SRC);
let lines = 0;
for (const file of files) {
  const text = readFileSync(file, "utf8");
  lines += text === "" ? 0 : text.split("\n").length - (text.endsWith("\n") ? 1 : 0);
}
const current = { srcTsFiles: files.length, srcTsLines: lines };

if (process.argv.includes("--update")) {
  writeFileSync(BASELINE, `${JSON.stringify(current, null, 2)}\n`);
  console.log(`ts-retirement baseline を更新: ${JSON.stringify(current)}`);
  process.exit(0);
}

const baseline = JSON.parse(readFileSync(BASELINE, "utf8"));
const over = [];
if (current.srcTsFiles > baseline.srcTsFiles) {
  over.push(`ファイル数 ${current.srcTsFiles} > baseline ${baseline.srcTsFiles}`);
}
if (current.srcTsLines > baseline.srcTsLines) {
  over.push(`行数 ${current.srcTsLines} > baseline ${baseline.srcTsLines}`);
}
if (over.length) {
  console.error("TS 版 (src/) が増えています。TS 版は廃止・撤廃対象で、新規機能は native (C++) へ入れます。");
  for (const line of over) console.error(`  ${line}`);
  console.error("例外が要る場合は tools/ts-retirement-baseline.json を上げ、理由を PR 本文に書いてください。");
  process.exit(1);
}
if (current.srcTsFiles < baseline.srcTsFiles || current.srcTsLines < baseline.srcTsLines) {
  console.error("TS 版が baseline より減っています。`node tools/check-ts-retirement.mjs --update` で baseline を下げてください。");
  console.error(`  現在 ${JSON.stringify(current)} / baseline ${JSON.stringify(baseline)}`);
  process.exit(1);
}
console.log(`ts-retirement OK: ${JSON.stringify(current)}`);
