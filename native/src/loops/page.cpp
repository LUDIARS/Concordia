// Domain: workflow-loops
// @spec ワークフローのループの見える化 / 5. 口と画面
#include "loops/page.hpp"

#include "web/screen_bar.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::loops {

namespace {

//MSVC の 1 つの文字列の上限 (約 16 KB) があるので、いくつかに分けて置く
constexpr const char* kStyle = R"CSS(
:root{color-scheme:light dark;--ground:#f4f5f2;--sheet:#fff;--ink:#1c2326;--soft:#566166;--line:#d3d8d6;--act:#0b5c6b;--on:#fff;--wash:#e3eff1;--bad:#a32a1d;--hold:#8a5300;--holdwash:#fbefd9;--shade:0 2px 3px #14252c0a}
@media(prefers-color-scheme:dark){:root{--ground:#14191b;--sheet:#1d2427;--ink:#e8ecea;--soft:#a3aeb1;--line:#374246;--act:#7cc7d6;--on:#0c2127;--wash:#213a41;--bad:#f29a8d;--hold:#ecbb6a;--holdwash:#3a2f1b;--shade:none}}
*{box-sizing:border-box;min-width:0}
body{margin:0;background:var(--ground);color:var(--ink);font:16px/1.6 system-ui,"Hiragino Sans","Noto Sans JP","Yu Gothic UI",Meiryo,sans-serif;line-break:strict;overflow-wrap:anywhere}
.wrap{max-width:72rem;margin:0 auto;padding:16px 16px 64px}
h1{font-size:1.5rem;line-height:1.2;margin:8px 0 0}h2{font-size:1.15rem;margin:36px 0 4px}h3{font-size:1.1rem;margin:0}
p{margin:4px 0}.soft{color:var(--soft);font-size:.875rem}a{color:var(--act)}
.notice{border:2px solid var(--bad);padding:8px 12px;border-radius:6px;font-size:.875rem;margin:12px 0}.notice:empty{display:none}
button,.btn{font:inherit;min-height:44px;color:var(--ink);background:var(--sheet);border:1px solid var(--line);border-radius:6px;padding:4px 14px;cursor:pointer}
.btn{display:inline-flex;align-items:center;text-decoration:none;color:var(--act)}
button[aria-pressed=true]{background:var(--ink);color:var(--ground);border-color:var(--ink)}
:focus-visible{outline:3px solid var(--act);outline-offset:2px}
[hidden]{display:none!important}
#vnote{margin-bottom:12px}.seg{display:inline-flex;margin-top:12px}.seg button:first-child{border-radius:6px 0 0 6px}.seg button:last-child{border-radius:0 6px 6px 0;border-left:0}
#sum{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:8px;margin:12px 0}
#sum button{padding:6px 4px;line-height:1.25;font-size:.8125rem}#sum b{display:block;font-size:1.5rem;font-variant-numeric:tabular-nums}
#sum .human b{color:var(--hold)}#sum .moving b{color:var(--act)}#sum .late b{color:var(--bad)}#sum [aria-pressed=true] b{color:inherit}
.cols{display:grid;gap:16px}
ul{list-style:none;margin:0;padding:0}
#list,.path,aside .detail,#sum button{box-shadow:var(--shade)}
#list{background:var(--sheet);border:1px solid var(--line);border-radius:13px;overflow:hidden}
#list>li+li{border-top:1px solid var(--line)}.none{padding:16px}
.row{display:grid;grid-template-columns:56px minmax(0,1fr) auto;gap:12px;align-items:center;width:100%;text-align:start;border:0;border-radius:0;padding:10px 12px;background:none}
.row[aria-expanded=true]{background:var(--wash)}
.row .n{font-weight:700;display:block}.row .w{display:block;font-size:.875rem;line-height:1.45}
.row .r{text-align:end;font-size:.8125rem;color:var(--soft);white-space:nowrap}.row .r b{display:block;font-size:1.0625rem;color:var(--ink)}
.human{--c:var(--hold)}.moving{--c:var(--act)}.late{--c:var(--bad)}.unknown,.resting{--c:var(--soft)}
.st{color:var(--c);font-weight:700}
.detail{padding:14px 14px 18px}
aside .detail{background:var(--sheet);border:1px solid var(--line);border-radius:13px}
.ring{display:block;width:100%;max-width:420px;margin:0 auto}
.ring text{fill:var(--ink);font-size:16px}.ring .big{font-size:34px;font-weight:700}.ring .cur{font-weight:700}.ring .dim{fill:var(--soft)}
@keyframes p{0%{r:16px;opacity:.55}100%{r:28px;opacity:0}}
.halo{animation:p 1.8s ease-out infinite}@media(prefers-reduced-motion:reduce){.halo{animation:none;opacity:.25}}
.wait{border-radius:8px;padding:10px 12px;margin:8px 0;background:var(--wash)}.wait.human{background:var(--holdwash)}
dl{display:grid;grid-template-columns:6.5em minmax(0,1fr);gap:6px 12px;margin:12px 0}dt{color:var(--soft);font-size:.875rem}dd{margin:0}
code{font:.8125rem/1.5 ui-monospace,Consolas,monospace;color:var(--soft)}
.laps li{display:grid;grid-template-columns:4em minmax(0,1fr) 5em;gap:8px;align-items:center;font-size:.875rem}.laps i{display:block;height:10px;border-radius:5px;background:var(--act)}.laps .t{text-align:end}
.steps li{padding:8px 0;border-top:1px solid var(--line);display:grid;grid-template-columns:1.8em minmax(0,1fr);font-size:.9375rem}.steps li.here{font-weight:700}.steps span{display:block;font-weight:400;font-size:.875rem}
.moves li{display:grid;grid-template-columns:7.5em minmax(0,1fr);gap:8px;font-size:.875rem;padding:4px 0;border-top:1px solid var(--line)}
summary{cursor:pointer;min-height:44px;display:flex;align-items:center;color:var(--act)}summary::before{content:"▸";margin-inline-end:8px}[open]>summary::before{content:"▾"}
#paths{display:grid;gap:12px;margin-top:10px}
.path{background:var(--sheet);border:1px solid var(--line);border-radius:13px;padding:12px}
.path ol{list-style:none;display:flex;margin:10px 0 0;padding:0}.path ol li{flex:1;text-align:center;font-size:.8125rem;line-height:1.3;position:relative}
.path ol li+li::before{content:"";position:absolute;top:17px;right:calc(50% + 17px);width:calc(100% - 34px);height:2px;background:var(--line)}
.path b{display:grid;place-items:center;min-width:34px;width:max-content;height:34px;padding:0 6px;margin:0 auto 4px;border-radius:17px;border:2px solid var(--line);font-size:1rem;color:var(--soft);position:relative;background:var(--sheet)}
.path .has b{background:var(--act);border-color:var(--act);color:var(--on)}.path .ask b{background:var(--hold);border-color:var(--hold)}.path .ask{color:var(--hold);font-weight:700}
.off{font-size:.875rem;color:var(--hold)}
@media(max-width:380px){.row{grid-template-columns:48px minmax(0,1fr) auto;gap:8px}}
@media(min-width:860px){.cols{grid-template-columns:minmax(0,1fr) minmax(0,1.05fr);align-items:start}aside{position:sticky;top:12px;max-height:calc(100vh - 24px);overflow:auto}#paths{grid-template-columns:repeat(2,minmax(0,1fr))}}
)CSS";

constexpr const char* kBody = R"HTML(
<div class="wrap">
<h1>ループ</h1>
<p class="notice" id="notice" role="status"></p>
<div class="seg" id="seg" role="group" aria-label="見え方" hidden><button id="v1" type="button">1件ずつ</button><button id="v2" type="button">件数だけ</button></div>
<p class="soft" id="vnote">読み込んでいます。</p>
<div id="sum" role="group" aria-label="状態で絞る" hidden></div>
<div class="cols"><div><ul id="list"></ul><p class="soft" id="quiet"></p></div><aside id="side"></aside></div>
<h2>通り抜ける仕事</h2><p class="soft">1件ごとに終わる流れです。数字は、いまその段にいる件数です。最後の段は、この30日に終わった件数です。</p>
<div id="paths"></div>
<noscript><p>この画面には JavaScript が要ります。</p></noscript>
</div>
)HTML";

//部品と、輪の図
constexpr const char* kScriptRing = R"JS(
"use strict";
const TOKEN_KEY = "concordia-admin-token";	//Web の画面と同じ置き場 (このタブの間だけ)
const EVERY = 15000;
const MARK = { human: ["人を待っている", "人"], moving: ["進んでいる", "▶"], late: ["遅れている", "!"], unknown: ["不明", "?"], resting: ["休み", "–"] };
const REASON = { first_seen: "見つけた", advanced: "進んだ", went_back: "戻った", new_lap: "次の周に入った", changed: "変わった" };
const $ = (id) => document.getElementById(id);
const wide = matchMedia("(min-width:860px)");
const state = { data: null, seen: "", items: true, filter: "", open: "", run: null, skew: 0, unfolded: new Set() };

//サーバーから来た値は、必ずこれを通して文字として入れる
const esc = (value) => String(value ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
const clock = new Intl.DateTimeFormat("ja-JP", { month: "numeric", day: "numeric", hour: "2-digit", minute: "2-digit" });
const when = (ms) => clock.format(new Date(ms));
function span(ms) {
	if (ms < 60000) return "1分未満";
	if (ms < 3600000) return Math.floor(ms / 60000) + "分";
	if (ms < 172800000) return Math.floor(ms / 3600000) + "時間";
	return Math.floor(ms / 86400000) + "日";
}
const now = () => Date.now() + state.skew;
const sinceText = (at, exact) => { const ms = Math.max(0, now() - at); return span(ms) + (exact || ms < 60000 ? "" : "以上"); };
const since = (item) => item.enteredAt === null ? "" : sinceText(item.enteredAt, item.enteredExactly);
const sinceTag = (item) => item.enteredAt === null ? "" : `<span data-at="${Number(item.enteredAt)}" data-exact="${item.enteredExactly ? 1 : 0}">${since(item)}</span>`;
const lapText = (loop, item) => !loop.lapUnit ? loop.lapAbout : item.lap > 0 ? item.lap + loop.lapUnit : "0" + loop.lapUnit.replace(/め$/, "");
const total = (loop) => loop.counts.reduce((a, b) => a + b, 0);
const idOf = (loop, item) => loop.id + "|" + item.key;

async function call(path) {
	const headers = {};
	try { const token = sessionStorage.getItem(TOKEN_KEY); if (token) headers["x-concordia-admin-token"] = token; } catch { /* 読めない環境では、トークン無しで見る */ }
	const response = await fetch(path, { headers, cache: "no-store" });
	if (!response.ok) throw new Error("サーバーが答えませんでした (" + response.status + ")");
	return response.json();
}

//---- 輪 ----
const point = (angle, radius, x = 200, y = 165) => [x + radius * Math.cos(angle), y + radius * Math.sin(angle)];
const angleOf = (index, count) => -Math.PI / 2 + index * 2 * Math.PI / count;
const arc = (a, b, radius, x, y) => { const p = point(a, radius, x, y), q = point(b, radius, x, y); return `M${p}A${radius} ${radius} 0 ${b - a > Math.PI ? 1 : 0} 1 ${q}`; };

const passed = (loop, item, i) => Boolean(item) && loop.ordered && item.step !== null && i < item.step;

function mini(loop, item) {
	const n = loop.steps.length, gap = .16;
	let out = "";
	for (let i = 0; i < n; i++) {
		const on = item ? i === item.step : loop.counts[i] > 0, past = passed(loop, item, i);
		out += `<path d="${arc(angleOf(i, n) - Math.PI / n + gap / 2, angleOf(i, n) + Math.PI / n - gap / 2, 22, 28, 28)}" fill="none" stroke-width="${on ? 9 : 4}" style="stroke:${on ? "var(--c)" : past ? "var(--act)" : "var(--line)"}"/>`;
	}
	return `<svg viewBox="0 0 56 56" width="100%" aria-hidden="true">${out}<text x="28" y="34" text-anchor="middle" style="fill:var(--ink);font-size:16px;font-weight:700">${item ? MARK[item.condition][1] : total(loop)}</text></svg>`;
}

function detour(loop, n) {
	if (!loop.detour) return "";
	const a = angleOf(loop.detour.from, n), b = angleOf(loop.detour.to, n), mid = (a + b) / 2, word = loop.detour.label;
	const q = point(mid, 157), at = point(mid, 141), down = Math.sin(mid) > .9;
	const from = point(a + (b - a) * .12, 107), to = point(b - (b - a) * .14, 107);
	const text = word.length > 4 && !down ? `<tspan x="${at[0] + 8}">${esc(word.slice(0, 3))}</tspan><tspan x="${at[0] + 8}" dy="18">${esc(word.slice(3))}</tspan>` : esc(word);
	return `<path d="M${from}Q${q} ${to}" fill="none" stroke-width="2.5" stroke-dasharray="5 5" style="stroke:var(--soft)" marker-end="url(#ar)"/>` +
		`<text class="dim" x="${at[0] + (down ? 0 : 8)}" y="${at[1] + (down ? 18 : 5)}" text-anchor="${down ? "middle" : "start"}" style="font-size:15px">${text}</text>`;
}

function node(loop, item, i, n) {
	const angle = angleOf(i, n), [x, y] = point(angle, 95), [u, v] = point(angle, 119), c = Math.cos(angle);
	const here = item ? i === item.step : loop.counts[i] > 0, past = passed(loop, item, i);
	let out = here && item && item.condition !== "resting" ? `<circle class="halo" cx="${x}" cy="${y}" r="16" style="fill:var(--c)"/>` : "";
	out += here
		? `<circle cx="${x}" cy="${y}" r="17" style="fill:var(--c)"/><text x="${x}" y="${y + 6}" text-anchor="middle" style="fill:var(--on);font-weight:700">${item ? MARK[item.condition][1] : loop.counts[i]}</text>`
		: `<circle cx="${x}" cy="${y}" r="8" stroke-width="3" style="fill:${past ? "var(--act)" : "var(--sheet)"};stroke:${past ? "var(--act)" : "var(--line)"}"/>`;
	const side = Math.abs(c) < .2;
	return out + `<text class="${here ? "cur" : "dim"}" x="${u}" y="${v + (side ? (Math.sin(angle) < 0 ? -2 : 14) : 6)}" text-anchor="${side ? "middle" : c > 0 ? "start" : "end"}">${esc(loop.steps[i].label)}</text>`;
}

function ring(loop, item) {
	const n = loop.steps.length, gap = .2;
	let out = '<defs><marker id="ar" viewBox="0 0 8 8" refX="5" refY="4" markerWidth="4.5" markerHeight="4.5" orient="auto"><path d="M0 0L8 4L0 8Z" style="fill:var(--soft)"/></marker></defs>';
	for (let i = 0; i < n; i++) {
		const past = passed(loop, item, i);
		out += `<path d="${arc(angleOf(i, n) + gap, angleOf(i + 1, n) - gap, 95)}" fill="none" stroke-width="${past ? 6 : 3}" style="stroke:${past ? "var(--act)" : "var(--line)"}" ${past ? "" : 'marker-end="url(#ar)"'}/>`;
	}
	out += detour(loop, n);
	for (let i = 0; i < n; i++) out += node(loop, item, i, n);
	out += item
		? `<text class="big" x="200" y="164" text-anchor="middle">${esc(loop.lapUnit ? lapText(loop, item) : "今日")}</text><text class="dim" x="200" y="190" text-anchor="middle" ${item.enteredAt === null ? "" : `data-at="${Number(item.enteredAt)}" data-exact="${item.enteredExactly ? 1 : 0}"`}>${since(item)}</text>`
		: `<text class="big" x="200" y="177" text-anchor="middle">${total(loop)}件</text>`;
	const words = item ? loop.title + "、" + lapText(loop, item) + "、いま " + stepName(loop, item) + "、" + MARK[item.condition][0] : loop.title + "、" + loop.steps.map((s, i) => s.label + " " + loop.counts[i] + "件").join("、");
	return `<svg class="ring" viewBox="0 0 400 335" role="img" aria-label="${esc(words)}">${out}</svg>`;
}
)JS";

//一覧と、1 件の中身
constexpr const char* kScriptList = R"JS(
//---- 1 件の中身 ----
const stepName = (loop, item) => item.step === null ? "知らない段 (" + item.code + ")" : loop.steps[item.step].label;

function lapBars(loop, run) {
	if (!run || !run.laps.length) return "";
	const longest = Math.max(...run.laps.map((lap) => lap.endedAt - lap.startedAt), 1);
	return `<p class="soft">前の周</p><ul class="laps">${run.laps.map((lap) => {
		const length = lap.endedAt - lap.startedAt;
		return `<li><span>${Number(lap.number)}${esc(loop.lapUnit)}</span><i style="width:${Math.max(2, Math.round(length / longest * 100))}%"></i><span class="t">${span(length)}</span></li>`;
	}).join("")}</ul>`;
}

function fold(name, title, inside) {
	return `<details data-fold="${name}" ${state.unfolded.has(name) ? "open" : ""}><summary>${title}</summary>${inside}</details>`;
}

function moves(loop, run) {
	if (!run || !run.steps.length) return "";
	return fold("moves", "段の移り", `<ul class="moves">${run.steps.slice().reverse().map((step) =>
		`<li><span class="soft">${when(step.at)}</span><span>${esc(step.step === null ? step.code : loop.steps[step.step].label)} <code>${esc(step.code)}</code>　${esc(REASON[step.reason] || "")}</span></li>`).join("")}</ul>`);
}

function facts(loop, item, run) {
	const rows = [];
	if (item) {
		rows.push(["次へ進む条件", item.step === null ? "この版の Cc が知らない段なので、分かりません" : loop.steps[item.step].next]);
		if (item.dueAt !== null) rows.push(["遅れとみなす時刻", when(item.dueAt)]);
		if (loop.lapUnit) {
			const from = item.lapCountedHere && run && run.recordedFrom ? `（${when(run.recordedFrom)} から数えた数）` : "";
			rows.push(["何周めか", loop.lapAbout + "の " + lapText(loop, item) + from]);
		}
	}
	rows.push(["戻るとき", loop.back], ["元のデータ", loop.source]);
	return `<dl>${rows.map(([name, value]) => `<dt>${name}</dt><dd>${esc(value)}</dd>`).join("")}</dl>`;
}

function detail(loop, item) {
	const run = item && state.run && state.run.id === idOf(loop, item) ? state.run.data : null;
	const steps = loop.steps.map((step, i) => `<li class="${item && i === item.step ? "here" : ""}"><span>${i + 1}</span><div>${esc(step.label)}<span><code>${esc(step.code)}</code></span><span>次へ: ${esc(step.next)}</span></div></li>`).join("");
	return `<div class="detail ${item ? item.condition : "moving"}"><h3>${esc(loop.title)}${item ? ` <span class="soft">${esc(item.label)}</span>` : ""}</h3>${ring(loop, item)}` +
		(item ? `<div class="wait ${item.condition}"><span class="st">${MARK[item.condition][0]}</span>　${esc(item.who)}<br>${esc(item.what)}</div>` : "") +
		(loop.warning ? `<p class="off">${esc(loop.warning)}</p>` : "") + facts(loop, item, run) + (item ? lapBars(loop, run) + moves(loop, run) : "") +
		fold("steps", "段の一覧とコードの名前", `<ul class="steps">${steps}</ul>`) +
		(item && loop.link ? `<p><a class="btn" href="${esc(loop.link.item ? loop.link.item + encodeURIComponent(item.key) : loop.link.href)}">${esc(loop.link.label)}</a></p>` : "") + "</div>";
}

//---- 一覧 ----
function rowsNow() {
	const loops = state.data.loops;
	const items = loops.flatMap((loop) => loop.items.map((item) => ({ id: idOf(loop, item), loop, item })));
	const counts = loops.filter((loop) => loop.used).map((loop) => ({ id: loop.id, loop, item: null }));
	if (!state.items) return state.data.maySeeItems ? counts : counts.concat(items);
	const order = ["human", "late", "unknown", "moving", "resting"];
	return items.filter((row) => !state.filter || row.item.condition === state.filter).sort((a, b) => order.indexOf(a.item.condition) - order.indexOf(b.item.condition));
}

function rowHtml({ id, loop, item }) {
	const open = id === state.open;
	const words = item
		? `<span class="w soft">${esc(item.label)}</span><span class="w"><span class="st">${MARK[item.condition][0]}</span>・${esc(stepName(loop, item))}</span>`
		: `<span class="w">${loop.steps.map((step, i) => loop.counts[i] ? esc(step.label) + " " + loop.counts[i] : "").filter(Boolean).join("、") || "いまは 0 件"}</span>`;
	return `<li><button type="button" class="row ${item ? item.condition : "moving"}" data-open="${esc(id)}" aria-expanded="${open}">${mini(loop, item)}<span><span class="n">${esc(loop.title)}</span>${words}</span>` +
		`<span class="r">${item ? `<b>${esc(loop.lapUnit ? lapText(loop, item) : "")}</b>${sinceTag(item)}` : `<b>${total(loop)}件</b>`}</span></button>${open && !wide.matches ? detail(loop, item) : ""}</li>`;
}

function pathHtml(path) {
	const steps = path.steps.map((step, i) => `<li class="${path.counts[i] ? "has" : ""} ${path.person === i && path.counts[i] ? "ask" : ""}"><b>${path.counts[i]}</b>${esc(step.label)}</li>`).join("");
	const asides = path.asides.map((aside) => esc(aside.label) + " " + aside.count + "件").join("、");
	return `<section class="path"><h3>${esc(path.title)}</h3><ol>${steps}</ol>${asides ? `<p class="soft">ほかに、${asides}</p>` : ""}</section>`;
}

function notes() {
	const { loops, paths, maySeeItems } = state.data, all = loops.concat(paths);
	const broken = all.filter((row) => !row.readable);
	$("notice").textContent = broken.length ? "いま読めない元のデータがあります: " + broken.map((row) => row.title + (row.readAt ? " (最後に読めたのは " + when(row.readAt) + ")" : "")).join("、") + "。ほかの物は今の様子です。" : "";
	$("vnote").textContent = state.items ? "管理者と手元の画面で見える形です。" : maySeeItems ? "組織のほかの人に見える形です。題、人、拠点の名前は出しません。" : "段ごとの件数だけを見せています。自分の拠点のオートループは、1件ずつ見られます。";
	const names = (rows) => rows.map((row) => row.title).join("、");
	const idle = loops.filter((loop) => loop.used && loop.readable && !total(loop)), off = all.filter((row) => !row.used);
	$("quiet").textContent = [state.items && idle.length ? "いま対象が無い: " + names(idle) + "。" : "", off.length ? "この Cc でまだ使っていない: " + names(off) + "。" : ""].join(" ");
}

function draw() {
	const focus = document.activeElement && document.activeElement.dataset ? { ...document.activeElement.dataset } : {};
	const rows = rowsNow();
	if (!rows.some((row) => row.id === state.open)) state.open = wide.matches && rows.length ? rows[0].id : "";
	const current = rows.find((row) => row.id === state.open);
	$("seg").hidden = !state.data.maySeeItems;
	const operations = state.data.loops.some((loop) => loop.id === "ana-flow" && loop.used);
	for (const link of document.querySelectorAll('.screens a[href^="/ana"]')) link.hidden = !operations;
	$("v1").ariaPressed = String(state.items);
	$("v2").ariaPressed = String(!state.items);
	$("sum").hidden = !state.items;
	const items = state.data.loops.flatMap((loop) => loop.items);
	$("sum").innerHTML = ["human", "moving", "late", "unknown"].map((key) =>
		`<button type="button" class="${key}" data-filter="${key}" aria-pressed="${state.filter === key}"><b>${items.filter((item) => item.condition === key).length}</b>${key === "human" ? "人待ち" : MARK[key][0]}</button>`).join("");
	$("list").innerHTML = rows.map(rowHtml).join("") || `<li class="none">${state.filter ? "この状態のループはありません。" : "いま見せるループはありません。"}</li>`;
	$("side").innerHTML = wide.matches && current ? detail(current.loop, current.item) : "";
	$("paths").innerHTML = state.data.paths.filter((path) => path.used).map(pathHtml).join("") || '<p class="soft">この Cc で使っている物はまだありません。</p>';
	notes();
	const again = focus.open ? `[data-open="${CSS.escape(focus.open)}"]` : focus.filter ? `[data-filter="${CSS.escape(focus.filter)}"]` : "";
	if (again && document.querySelector(again)) document.querySelector(again).focus({ preventScroll: true });
}

//---- 読む ----
async function loadRun() {
	const row = state.data && rowsNow().find((one) => one.id === state.open);
	if (!row || !row.item) return;
	try {
		const data = await call("/v1/loops/" + encodeURIComponent(row.loop.id) + "/" + encodeURIComponent(row.item.key));
		const text = row.id + JSON.stringify([data.laps, data.steps]);
		if (state.open !== row.id || (state.run && state.run.text === text)) return;
		state.run = { id: row.id, data, text };
		draw();
	} catch { /* 一覧から消えたばかりの物。次の読み直しで一覧も変わる */ }
}

async function load() {
	try {
		const data = await call("/v1/loops");
		state.skew = data.now - Date.now();
		const text = JSON.stringify([data.view, data.maySeeItems, data.loops.map((loop) => ({ ...loop, readAt: loop.readable ? 0 : loop.readAt })), data.paths.map((path) => ({ ...path, readAt: path.readable ? 0 : path.readAt }))]);
		if (!state.data) state.items = data.maySeeItems;
		state.data = data;
		//中身が同じなら描き直さない (開いた所と、読んでいる所を動かさない)
		if (text !== state.seen) { state.seen = text; draw(); }
		else if ($("notice").dataset.lost) notes();
		delete $("notice").dataset.lost;
		await loadRun();
	} catch (error) {
		$("notice").textContent = error.message + "。見えているのは、前に読んだ様子です。";
		$("notice").dataset.lost = "1";
	}
}

document.addEventListener("click", (event) => {
	const button = event.target.closest("button");
	if (!button || !state.data) return;
	if (button.id === "v1" || button.id === "v2") { state.items = button.id === "v1"; state.open = ""; draw(); loadRun(); }
	if (button.dataset.filter) { state.filter = state.filter === button.dataset.filter ? "" : button.dataset.filter; draw(); loadRun(); }
	if (button.dataset.open) {
		state.open = state.open === button.dataset.open && !wide.matches ? "" : button.dataset.open;
		draw();
		const shown = state.open && !wide.matches && document.querySelector(`[data-open="${CSS.escape(state.open)}"]`);
		if (shown && shown.getBoundingClientRect().top < 0) shown.scrollIntoView();
		loadRun();
	}
});
document.addEventListener("toggle", (event) => {
	const name = event.target.dataset && event.target.dataset.fold;
	if (name) state.unfolded[event.target.open ? "add" : "delete"](name);
}, true);
wide.addEventListener("change", () => { if (state.data) { draw(); loadRun(); } });
//開いている間だけ読む。隠れたタブでは止める
let timer = 0;
function schedule() {
	clearInterval(timer);
	if (document.hidden) return;
	load();
	timer = setInterval(() => {
		for (const at of document.querySelectorAll("[data-at]")) at.textContent = sinceText(Number(at.dataset.at), at.dataset.exact === "1");
		load();
	}, EVERY);
}
document.addEventListener("visibilitychange", schedule);
schedule();
)JS";

const std::string& script() {
	static const std::string kAll = std::string(kScriptRing) + kScriptList;
	return kAll;
}

} // namespace

const std::string& page() {
	static const std::string kPage = std::string("<!doctype html>\n<html lang=\"ja\">\n<head>\n<meta charset=\"utf-8\">\n"
												 "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n<title>ループ — Concordia</title>\n<style>") +
		kStyle + std::string(web::screen_bar_style()) + "</style>\n</head>\n<body>" + web::screen_bar(web::Screen::loops, {}) + kBody + "<script>" + script() + "</script>\n</body>\n</html>\n";
	return kPage;
}

const std::string& page_policy() {
	static const std::string kPolicy = "default-src 'none'; style-src 'unsafe-inline'; script-src 'sha256-" + lapilli::crypto::base64_encode(lapilli::crypto::sha256_raw(script())) +
		"'; connect-src 'self'; img-src 'self' data:; form-action 'none'; base-uri 'none'; frame-ancestors 'none'";
	return kPolicy;
}

} // namespace concordia::loops
