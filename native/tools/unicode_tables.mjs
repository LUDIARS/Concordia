// shared/unicode_tables.hpp を作る (計画の決定 61)。Unicode の正規化 (NFKC)・小文字化・句読点と記号の判定を JS と同じにするための表で、Node の持つ Unicode の版から書き出す。
//   node native/tools/unicode_tables.mjs > native/src/shared/unicode_tables.hpp
const chars = [];
for (let cp = 0x80; cp <= 0x10ffff; cp++) if (cp < 0xd800 || cp > 0xdfff) chars.push(cp);
const text = (cp) => String.fromCodePoint(cp);
const points = (s) => [...s].map((c) => c.codePointAt(0));
const isHangul = (cp) => cp >= 0xac00 && cp <= 0xd7a3;
const hex = (n) => `0x${n.toString(16).toUpperCase()}`;
const rows = (items, width = 12) => items.reduce((out, item, i) => out + (i % width ? "" : "\n\t") + item + ",", "");

function mapping(name, map) {
  const pool = [];
  const entries = [];
  for (const [cp, to] of map) {
    entries.push(`{${hex(cp)},${pool.length},${to.length}}`);
    pool.push(...to);
  }
  return `inline constexpr char32_t k${name}Pool[] = {${rows(pool.map(hex), 20)}\n};\ninline constexpr Mapping k${name}[] = {${rows(entries)}\n};\n`;
}

const plain = (cp) => text(cp).normalize("NFD") === text(cp);
// 並べ替えが起きるかどうかで結合クラスの大小を調べる (JS は結合クラスを教えない)
const swaps = (a, b) => `q${text(a)}${text(b)}`.normalize("NFD") !== `q${text(a)}${text(b)}`;
const LOWEST = 0x334, HIGHEST = 0x345;	// ccc 1 と 240 (最小と最大)
const marks = chars.filter((cp) => plain(cp) && (swaps(cp, LOWEST) || swaps(HIGHEST, cp) || cp === HIGHEST));
const classes = [];	// 小さい順の [代表, ...]
for (const mark of marks) {
  const at = classes.findIndex((group) => swaps(group[0], mark) || !swaps(mark, group[0]));
  if (at < 0) classes.push([mark]);
  else if (swaps(classes[at][0], mark)) classes.splice(at, 0, [mark]);
  else classes[at].push(mark);
}
const order = new Map(classes.flatMap((group, i) => group.map((mark) => [mark, i + 1])));
const runs = [];
for (const mark of marks) {
  const last = runs.at(-1);
  if (last && last[1] === mark - 1 && last[2] === order.get(mark)) last[1] = mark;
  else runs.push([mark, mark, order.get(mark)]);
}

const pairs = [];
for (const cp of [...Array(0x80).keys(), ...chars]) {
  if (isHangul(cp) || plain(cp) || text(cp).normalize("NFC") !== text(cp)) continue;
  const parts = points(text(cp).normalize("NFD"));
  const first = points(String.fromCodePoint(...parts.slice(0, -1)).normalize("NFC"));
  if (first.length === 1) pairs.push([first[0], parts.at(-1), cp]);
}
pairs.sort((a, b) => a[0] - b[0] || a[1] - b[1]);

// 正規表現の \p{P} と \p{S} に当たる字の区間
const signs = [];
for (const cp of [...Array(0x80).keys(), ...chars]) {
  if (!/[\p{P}\p{S}]/u.test(text(cp))) continue;
  if (signs.at(-1)?.[1] === cp - 1) signs.at(-1)[1] = cp;
  else signs.push([cp, cp]);
}

process.stdout.write(`// Domain: persistence
// 自動生成 (native/tools/unicode_tables.mjs、Unicode ${process.versions.unicode})。手で直さない。
#pragma once
#include <cstdint>

namespace concordia::shared::unicode_tables {

struct Mapping {
	char32_t from;
	std::uint16_t offset;
	std::uint8_t length;
};
struct MarkRun {
	char32_t first;
	char32_t last;
	std::uint8_t order;	//結合クラスの大小だけを表す番号 (0 は並べ替えない字)
};
struct Range {
	char32_t first;
	char32_t last;
};
struct Composition {
	char32_t first;
	char32_t second;
	char32_t composed;
};

${mapping("Decomposition", chars.filter((cp) => !isHangul(cp) && text(cp).normalize("NFKD") !== text(cp)).map((cp) => [cp, points(text(cp).normalize("NFKD"))]))}
${mapping("Lower", chars.filter((cp) => text(cp).toLowerCase() !== text(cp)).map((cp) => [cp, points(text(cp).toLowerCase())]))}
inline constexpr MarkRun kMarks[] = {${rows(runs.map(([a, b, c]) => `{${hex(a)},${hex(b)},${c}}`))}
};
inline constexpr Composition kCompositions[] = {${rows(pairs.map((p) => `{${p.map(hex).join(",")}}`))}
};
inline constexpr Range kSigns[] = {${rows(signs.map((p) => `{${p.map(hex).join(",")}}`))}
};

} // namespace concordia::shared::unicode_tables
`);
