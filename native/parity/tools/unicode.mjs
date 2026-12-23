// shared/unicode の期待値 (計画の決定 61): 決まった乱数で作った文字列を JS の normalize("NFKC") と toLowerCase に通す。
//   node native/parity/tools/unicode.mjs > native/parity/fixtures/unicode.json
let seed = 20261224;
const random = (n) => { seed = (seed * 1103515245 + 12345) % 2147483648; return Math.floor((seed / 2147483648) * n); };
const range = (first, last) => () => first + random(last - first + 1);
const sources = [range(0x20, 0x7e), range(0xa0, 0x24f), range(0x300, 0x36f), range(0x370, 0x3ff), range(0x400, 0x52f), range(0x591, 0x5c7), range(0x64b, 0x65f), range(0x900, 0x9ff), range(0x1100, 0x11ff),
  range(0x1e00, 0x1fff), range(0x2000, 0x214f), range(0x2460, 0x24ff), range(0x3041, 0x30ff), range(0x3099, 0x309a), range(0x3131, 0x33ff), range(0xac00, 0xd7a3), range(0xf900, 0xfb4f), range(0xfe30, 0xffee), range(0x1d400, 0x1d7ff), range(0x1f100, 0x1f1ff)];
const cases = ["", "abc", "ｶﾞｷﾞ㌔", "ﾊﾟｰﾃｨ", "Ｄｅｖ　Ｌｅａｄ", "①②", "が", "か\u3099", "ΑΣ", "ΑΣΑ", "İstanbul", "각", "e\u0301\u0323", "q\u0301\u0327\u0323"];
for (let i = 0; i < 600; i++) {
  // 同じ範囲の字が続くと合成と並べ替えが起きやすい
  let source = sources[random(sources.length)], text = "";
  for (let n = 1 + random(8); n > 0; n--) { if (random(3) === 0) source = sources[random(sources.length)]; text += String.fromCodePoint(source()); }
  cases.push(text);
}
process.stdout.write(`[\n${cases.map((text) => JSON.stringify([text, text.normalize("NFKC"), text.includes("Σ") && !/^[ΑΣ]+$/.test(text) ? null : text.toLowerCase()])).join(",\n")}\n]\n`);
