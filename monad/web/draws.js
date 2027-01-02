// Domain: declarative-ui
// 宣言で書けない見せ方 (custom の draw)。Cc だけの物で、AIFormat の写しではない。決まり: 通信しない、値は文字として置く (HTML にしない)、色は screen.css の変数だけ。
//   CC_DRAWS = { 名前: (with の値, { el }) => 見せる物 }
"use strict";

// Markdown のうち、見出し・箇条書き・引用・コード・強調・リンクだけを見せる。HTML は文字のまま出す。リンクは https だけ
function drawMarkdown({ text }, { el }) {
  const inline = (line) => {
    const out = [], pattern = /`([^`]+)`|\*\*([^*]+)\*\*|\[([^\]]+)\]\((https:\/\/[^\s)]+)\)|(https:\/\/[^\s<>）」、。]+)/g;
    let from = 0;
    for (const found of line.matchAll(pattern)) {
      if (found.index > from) out.push(line.slice(from, found.index));
      const [all, code, strong, label, to, bare] = found;
      out.push(code ? el("code", {}, code) : strong ? el("strong", {}, strong) : el("a", { class: "ui-link-inline", href: to ?? bare, target: "_blank", rel: "noreferrer" }, label ?? bare));
      from = found.index + all.length;
    }
    return [...out, line.slice(from)];
  };
  const out = [], lines = String(text ?? "").split(/\r?\n/);
  for (let i = 0; i < lines.length; i += 1) {
    const line = lines[i];
    if (/^```/.test(line)) { const code = []; for (i += 1; i < lines.length && !/^```/.test(lines[i]); i += 1) code.push(lines[i]); out.push(el("pre", { tabindex: "0" }, el("code", {}, code.join("\n")))); continue; }
    const head = /^(#{1,6}) +(.*)$/.exec(line), item = /^\s*(?:[-*]|\d+\.) +(.*)$/.exec(line), quote = /^> ?(.*)$/.exec(line);
    if (head) out.push(el("p", { class: "cc-md-head" }, inline(head[2])));
    else if (item) { const last = out.at(-1), made = el("li", {}, inline(item[1])); if (last?.nodeName === "UL") last.append(made); else out.push(el("ul", {}, made)); }
    else if (quote) out.push(el("blockquote", {}, inline(quote[1])));
    else if (line.trim()) { const last = out.at(-1); if (last?.nodeName === "P" && !last.className && lines[i - 1]?.trim()) last.append("\n", ...inline(line).filter((one) => one !== "")); else out.push(el("p", {}, inline(line))); }
  }
  return el("div", { class: "cc-md" }, out);
}

// 折れ線。names は by の値の言い換え。rows は 1 件ずつの並びで、time は時刻の項目 (秒、ミリ秒、ISO のどれか)、value は数の項目、by は線を分ける項目 (無ければ 1 本)
function drawLines({ rows, time, value, by, names = {}, unit = "", label = "" }, { el }) {
  const svg = (name, more, ...inside) => { const out = document.createElementNS("http://www.w3.org/2000/svg", name); for (const [key, one] of Object.entries(more)) out.setAttribute(key, one); out.append(...inside); return out; };
  const groups = new Map();
  for (const row of Array.isArray(rows) ? rows : []) { const raw = row[time], at = new Date(typeof raw === "number" && raw < 1e11 ? raw * 1000 : raw).getTime(), y = Number(row[value]); if (!Number.isFinite(at) || !Number.isFinite(y)) continue; const name = by ? String(row[by] ?? "") : ""; if (!groups.has(name)) groups.set(name, []); groups.get(name).push([at, y]); }
  const all = [...groups.values()].flat();
  if (!all.length) return el("p", { class: "ui-soft" }, "描ける値がありません。");
  const [from, to] = [Math.min(...all.map(([at]) => at)), Math.max(...all.map(([at]) => at))], top = Math.max(...all.map(([, y]) => y), 1), W = 640, H = 180;
  const x = (at) => (to === from ? W / 2 : ((at - from) / (to - from)) * W), y = (one) => H - (one / top) * (H - 12) - 2;
  const number = new Intl.NumberFormat("ja-JP", { maximumFractionDigits: 2 }), day = new Intl.DateTimeFormat("ja-JP", { month: "numeric", day: "numeric", hour: "numeric", minute: "2-digit" });
  const lines = [...groups].map(([, points], i) => svg("polyline", { class: "cc-line", "data-n": String(i % 6), points: points.sort(([a], [b]) => a - b).map(([at, one]) => `${x(at).toFixed(1)},${y(one).toFixed(1)}`).join(" ") }));
  return el("figure", { class: "cc-chart" },
    svg("svg", { viewBox: `0 0 ${W} ${H}`, role: "img", "aria-label": `${label} 最大 ${number.format(top)}${unit}` }, ...lines),
    el("figcaption", { class: "ui-soft" }, `${day.format(from)} から ${day.format(to)}、最大 ${number.format(top)}${unit}`),
    by && el("ul", { class: "cc-keys" }, [...groups].map(([name, points], i) => el("li", {}, el("span", { class: "cc-key", "data-n": String(i % 6) }), `${names[name] ?? (name || "名前なし")} ${number.format(points.at(-1)[1])}${unit}`))));
}

const CC_DRAWS = { markdown: drawMarkdown, lines: drawLines };
