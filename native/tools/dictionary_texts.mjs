// dictionary/builtin_texts.hpp を作る: 組織の辞書が初めから持つ文 (差し込みの文の既定・手引きの既定・参照ファイル・ユースケースの雛形)。
// TS 版 (src/control/major-inject-catalog.ts・inject-manual-seed.ts・src/dialogue/formats.ts と rule/・skills/ のファイル) から書き出す。
//   ZOD_DIR=<zod の場所> YAML_DIR=<js-yaml の場所> node --experimental-transform-types --no-warnings native/tools/dictionary_texts.mjs > native/src/dictionary/builtin_texts.hpp
// C++ の 1 つの文字列は MSVC の上限 (16KB) より小さく切る。読む側 (dictionary/builtin.cpp) がつないで JSON として読む。
import { readFileSync } from "node:fs";
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
register("../parity/tools/ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR, yamlDir: process.env.YAML_DIR } });
const root = new URL("../../", import.meta.url);
const load = (path) => import(new URL(`src/${path}`, root).href);
const { builtinTexts } = await import("../parity/tools/builtin-texts.mjs");

const texts = await builtinTexts(load, (path) => readFileSync(new URL(path, root), "utf8"));
const LIMIT = 6000;	// 1 つの文字列の UTF-8 のバイト数
const chunks = [];
const push = (text) => {
  let part = "";
  let size = 0;
  for (const char of text) {
    const bytes = Buffer.byteLength(char);
    if (size + bytes > LIMIT) {
      chunks.push(part);
      part = "";
      size = 0;
    }
    part += char;
    size += bytes;
  }
  if (part) chunks.push(part);
};
const groups = Object.entries(texts);
groups.forEach(([name, items], at) => {
  push(`${at ? "," : "{"}${JSON.stringify(name)}:[\n`);
  items.forEach((item, index) => push(`${JSON.stringify(item)}${index + 1 < items.length ? "," : ""}\n`));
  push("]");
});
push("}");
const literal = chunks.map((chunk) => {
  if (chunk.includes(')cc"')) throw new Error("the raw string delimiter appears in a text");
  return `\tR"cc(${chunk})cc",\n`;
}).join("");
process.stdout.write(`// Domain: org-dictionary\n//native/tools/dictionary_texts.mjs が書き出した物。手で直さない\n#pragma once\n#include <string_view>\n\nnamespace concordia::dictionary {\n\ninline constexpr std::string_view kBuiltinTexts[] = {\n${literal}};\n\n} // namespace concordia::dictionary\n`);
process.exit(0);
