#!/usr/bin/env node
// praesidium.json (Revisor の審査が C++ を調べるときの設定) に、変えた C++ のファイルの行を書く。
// Revisor は、変えた .cpp が 1 つでもここに無ければ審査を止める (native.configuration-required)。
//
//   node native/tools/sync-praesidium.mjs --base <ref> [--check]
//
// - <ref> との分かれ目から変えた .cpp の行だけを作り直す。ほかの行は触らない (行を変えたファイルも調べる対象になり、
//   1 回に調べられる 256 件を超えるため)。消えたファイルの行は外す
// - 調べる数 (変えた .cpp と .hpp、行を変えた .cpp) も数え、256 件を超えれば失敗にする
// - 値は CMake に合わせる: 標準は CMAKE_CXX_STANDARD、defines は concordia_configure_target が MSVC に渡す物と lapilli_boost の物、
//   includes は target_include_directories、packages は concordia_core・concordia_ana・concordia_chain がつなぐ部品
// - packages は審査をする PC に登録した頭ファイルの名前。lp- と lr- と pt- と celeritas- の後ろは commit の先頭 12 桁。
//   版を上げたら、先に登録してから下の名前を替える
// --check は書かずに、書く物と違えば 1 で終わる。
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';

const ROOT = resolve(import.meta.dirname, '../..');
const OUTPUT = join(ROOT, 'praesidium.json');
const LIMIT = 256;

const LAPILLI = 'lp-1e0376759104';
const LAPILLI_SQLITE = 'lp-sqlite-1e0376759104';
const LORICA = 'lr-bf6e494bb709';
const PORTUS = 'pt-92c41857252d';
const CELERITAS = 'celeritas-e59ac62f2c16';
const JSON_LIBRARY = 'odeum-json-3-11-3';
const BOOST = 'odeum-boost-1-87-0';
const OPENSSL = 'odeum-openssl-3';

// 頭ファイルは、それを見られる最初の行の設定で調べられる。行ごとに違うと、頭ファイルが要る物を持たない行に当たって落ちるので、全部の行に同じ物を書く
const PACKAGES = [LAPILLI, LAPILLI_SQLITE, LORICA, JSON_LIBRARY, OPENSSL, BOOST, PORTUS, CELERITAS];
const DEFINES = [
  ...['NOMINMAX', 'WIN32_LEAN_AND_MEAN', '_WIN32_WINNT=0x0A00', '_CRT_SECURE_NO_WARNINGS'],
  ...['BOOST_ERROR_CODE_HEADER_ONLY', 'BOOST_ASIO_NO_DEPRECATED'],
];

const args = process.argv.slice(2);
const check = args.includes('--check');
const base = args[args.indexOf('--base') + 1];
if (!args.includes('--base') || !base || base.startsWith('-')) {
  process.stderr.write('使い方: node native/tools/sync-praesidium.mjs --base <ref> [--check]\n');
  process.exit(2);
}

const git = (...argv) => execFileSync('git', argv, { cwd: ROOT, encoding: 'utf8', maxBuffer: 64 * 1024 * 1024 });
const paths = (...argv) => git(...argv).split('\0').filter(Boolean);
const isUnit = (file) => /\.(cpp|cc|cxx)$/.test(file);

/** そのファイルの target が持つ include の置き場。 */
function includesOf(file) {
  if (file.startsWith('native/fuzz/')) return ['native/src', 'native/fuzz'];
  if (file.startsWith('native/tests/')) return ['native/src', 'native/tests'];
  return ['native/src'];
}

const entryOf = (file) => ({ file, standard: 'c++23', includes: includesOf(file), defines: DEFINES, packages: PACKAGES });

const read = (text) => JSON.parse(text).native ?? [];
const mergeBase = git('merge-base', base, 'HEAD').trim();
const changed = new Set([
  ...paths('diff', '--name-only', '-z', '--no-renames', '--diff-filter=d', mergeBase, '--', 'native'),
  ...paths('ls-files', '--others', '--exclude-standard', '-z', '--', 'native'),
]);
const tracked = new Set([...paths('ls-files', '-z', '--', 'native'), ...changed].filter((file) => existsSync(join(ROOT, file))));
const current = existsSync(OUTPUT) ? readFileSync(OUTPUT, 'utf8').replace(/\r\n/g, '\n') : '';

const entries = new Map((current ? read(current) : []).filter((unit) => tracked.has(unit.file)).map((unit) => [unit.file, unit]));
for (const file of changed) {
  if (isUnit(file)) entries.set(file, entryOf(file));
}
const native = [...entries.values()].sort((a, b) => (a.file < b.file ? -1 : 1));
// 置き場ごとの最初の行は、頭ファイルを調べるのに使われる。いつも今の版にしておく
for (const root of ['native/src', 'native/tests', 'native/fuzz']) {
  const at = native.findIndex((unit) => unit.includes?.includes(root));
  if (at >= 0) native[at] = entryOf(native[at].file);
}
const rest = current ? Object.fromEntries(Object.entries(JSON.parse(current)).filter(([key]) => key !== 'version' && key !== 'native')) : {};
const text = `${JSON.stringify({ version: 1, native, ...rest }, null, 2)}\n`;

const key = (unit) => JSON.stringify(unit, Object.keys(unit).sort());
const before = new Map((paths('ls-tree', '-z', '--name-only', mergeBase, '--', 'praesidium.json').length ? read(git('show', `${mergeBase}:praesidium.json`)) : [])
  .map((unit) => [unit.file, key(unit)]));
const examined = new Set([...changed].filter((file) => isUnit(file) || /\.(hpp|h)$/.test(file)));
for (const unit of native) {
  if (before.get(unit.file) !== key(unit)) examined.add(unit.file);
}
// 差し込み (.inc・.def) を変えると、置き場が見える行が全部調べる対象になる。表は頭ファイル (.hpp) にする
if ([...changed].some((file) => /\.(inc|def)$/.test(file))) for (const unit of native) examined.add(unit.file);

if (check) {
  if (current !== text) {
    process.stderr.write('praesidium.json が古い。node native/tools/sync-praesidium.mjs --base <ref> で作り直す\n');
    process.exit(1);
  }
} else {
  writeFileSync(OUTPUT, text, 'utf8');
}
process.stdout.write(`praesidium.json: ${native.length} 行、この変更で調べる物 ${examined.size} 件 (上限 ${LIMIT})\n`);
if (examined.size > LIMIT) {
  process.stderr.write('1 回で調べられる数を超えている。PR を分ける\n');
  process.exit(1);
}
