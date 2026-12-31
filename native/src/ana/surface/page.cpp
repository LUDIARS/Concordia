// Domain: ana-engine
#include "ana/surface/page.hpp"

namespace concordia::ana::surface {

namespace {

//MSVC の 1 つの文字列の上限 (約 16 KB) があるので、いくつかに分けて置く
constexpr const char* kStyle = R"CSS(
:root {
	color-scheme: light dark;
	--ground: #f4f5f2; --sheet: #ffffff; --ink: #1c2326; --soft: #566166; --line: #d3d8d6;
	--act: #0b5c6b; --act-ink: #ffffff; --wash: #e3eff1;
	--good: #1e6b3a; --bad: #a32a1d; --hold: #8a5300; --quiet: #566166;
}
@media (prefers-color-scheme: dark) {
	:root {
		--ground: #14191b; --sheet: #1d2427; --ink: #e8ecea; --soft: #a3aeb1; --line: #374246;
		--act: #7cc7d6; --act-ink: #0c2127; --wash: #213a41;
		--good: #82cf9b; --bad: #f29a8d; --hold: #ecbb6a; --quiet: #a3aeb1;
	}
}
* { box-sizing: border-box; }
body {
	margin: 0; background: var(--ground); color: var(--ink);
	font: 16px/1.7 system-ui, "Hiragino Sans", "Noto Sans JP", "Yu Gothic UI", Meiryo, sans-serif;
	line-break: strict; overflow-wrap: anywhere;
}
.wrap { max-width: 56rem; margin: 0 auto; padding: 1.25rem 1rem 4rem; }
header { display: flex; flex-wrap: wrap; gap: .25rem 1rem; align-items: baseline; justify-content: space-between; }
h1 { font-size: 1.25rem; margin: 0; }
h2 { font-size: 1.05rem; margin: 2.25rem 0 .6rem; }
h3 { font-size: 1.15rem; line-height: 1.5; margin: .15rem 0 .4rem; }
p { margin: .4rem 0; }
.soft { color: var(--soft); font-size: .9rem; }
a { color: var(--act); }
button, input {
	font: inherit; min-height: 2.75rem; padding: .4rem 1.1rem; border-radius: .4rem;
	border: 1px solid var(--soft); background: var(--sheet); color: var(--ink);
}
button { cursor: pointer; }
button:disabled { opacity: .55; cursor: default; }
button.main { background: var(--act); border-color: var(--act); color: var(--act-ink); font-weight: 600; }
:focus-visible { outline: 3px solid var(--act); outline-offset: 2px; }
.row { display: flex; flex-wrap: wrap; gap: .5rem; margin-top: .8rem; }
.sheet { background: var(--sheet); border: 1px solid var(--line); border-radius: .6rem; padding: 1rem 1.15rem; margin: 0 0 1rem; }
.sheet.mine { border-color: var(--act); border-width: 2px; }
.confirm { background: var(--wash); border-radius: .4rem; padding: .8rem 1rem; margin-top: .9rem; }
.confirm p { margin-top: 0; font-weight: 600; }
.notice { background: var(--wash); border-radius: .4rem; padding: .7rem 1rem; margin: 1rem 0; }
.notice.bad { background: none; border: 2px solid var(--bad); }
.notice:empty { display: none; }
dl { display: grid; grid-template-columns: 7rem 1fr; gap: .3rem 1rem; margin: .8rem 0; }
dt { color: var(--soft); font-size: .9rem; }
dd { margin: 0; }
ul.list, ol.list { list-style: none; margin: 0; padding: 0; background: var(--sheet); border: 1px solid var(--line); border-radius: .6rem; }
.list > li { padding: .75rem 1.15rem; border-top: 1px solid var(--line); }
.list > li:first-child { border-top: 0; }
.top { display: flex; flex-wrap: wrap; gap: .15rem .8rem; align-items: baseline; }
.list a { font-weight: 600; }
.mark { font-size: .85rem; font-weight: 600; white-space: nowrap; color: var(--quiet); }
.mark::before { content: attr(data-sign); display: inline-block; width: 1.4em; text-align: center; }
.mark.good { color: var(--good); } .mark.bad { color: var(--bad); } .mark.hold { color: var(--hold); } .mark.act { color: var(--act); }
li.here { border-left: 4px solid var(--act); }
li.below { padding-left: 2.6rem; }
time { font-variant-numeric: tabular-nums; }
details { margin-top: .8rem; }
summary { cursor: pointer; color: var(--act); min-height: 2rem; }
pre { font-size: .8rem; line-height: 1.5; white-space: pre-wrap; overflow-wrap: anywhere; background: var(--ground); padding: .7rem; border-radius: .4rem; max-height: 24rem; overflow: auto; }
.figures { display: grid; grid-template-columns: repeat(auto-fit, minmax(12rem, 1fr)); gap: .2rem 1.5rem; }
.figures div { display: flex; justify-content: space-between; gap: 1rem; border-bottom: 1px solid var(--line); padding: .25rem 0; }
.figures b { font-variant-numeric: tabular-nums; }
@media (max-width: 34rem) {
	dl { grid-template-columns: 1fr; gap: 0; }
	dd { margin-bottom: .5rem; }
	.row button { flex: 1 1 8rem; }
}
)CSS";

constexpr const char* kBody = R"HTML(
<div class="wrap">
	<header>
		<h1>運営</h1>
		<p class="soft" id="who"></p>
	</header>
	<div id="notice" class="notice" role="status" aria-live="polite"></div>
	<main id="main"><p class="soft">読み込んでいます。</p></main>
	<noscript><p>この画面には JavaScript が要ります。</p></noscript>
</div>
)HTML";

constexpr const char* kElements = R"JS(
"use strict";
//値は必ず文字として入れる
function el(tag, props, ...children) {
	const node = document.createElement(tag);
	for (const [name, value] of Object.entries(props || {})) {
		if (value === undefined || value === null || value === false) continue;
		if (name === "on") node.addEventListener("click", value);
		else node.setAttribute(name, value === true ? "" : String(value));
	}
	for (const child of children.flat(Infinity)) {
		if (child === undefined || child === null || child === false || child === "") continue;
		node.append(child instanceof Node ? child : document.createTextNode(String(child)));
	}
	return node;
}

)JS";

//部品と、サーバーとのやり取り
constexpr const char* kScriptBase = R"JS(
const TOKEN_KEY = "concordia-admin-token";	//Web の画面と同じ置き場 (このタブの間だけ)
const $ = (id) => document.getElementById(id);
const state = { runs: [], decisions: [], verified: false, detail: null, seen: "", pending: null, busy: false, asking: false };

function readToken() { try { return sessionStorage.getItem(TOKEN_KEY) || ""; } catch { return ""; } }
function keepToken(value) {
	try { if (value) sessionStorage.setItem(TOKEN_KEY, value); else sessionStorage.removeItem(TOKEN_KEY); } catch { /* 覚えられない環境では毎回入れる */ }
}

async function call(path, body) {
	const headers = {};
	const token = readToken();
	if (token) headers["x-concordia-admin-token"] = token;
	if (body !== undefined) headers["content-type"] = "application/json";
	const response = await fetch("/v1/ana/" + path, { method: body === undefined ? "GET" : "POST", headers, body: body === undefined ? undefined : JSON.stringify(body), cache: "no-store" });
	const data = await response.json().catch(() => ({}));
	if (!response.ok) throw Object.assign(new Error(data.message || "サーバーが答えませんでした (" + response.status + ")"), { code: data.error });
	return data;
}

function say(text, bad) {
	$("notice").textContent = text || "";
	$("notice").className = bad ? "notice bad" : "notice";
}

const clock = new Intl.DateTimeFormat("ja-JP", { month: "numeric", day: "numeric", hour: "2-digit", minute: "2-digit" });
const when = (iso) => el("time", { datetime: iso }, clock.format(new Date(iso)));
function span(ms) {
	if (ms < 60000) return Math.max(1, Math.round(ms / 1000)) + " 秒";
	if (ms < 3600000) return Math.round(ms / 60000) + " 分";
	if (ms < 172800000) return Math.round(ms / 3600000) + " 時間";
	return Math.round(ms / 86400000) + " 日";
}
function deadline(iso) {
	const left = new Date(iso) - Date.now();
	return [when(iso), left > 0 ? " (あと " + span(left) + ")" : " (過ぎています)"];
}

const MARKS = {
	running: ["▶", "act"], waiting_person: ["●", "hold"], blocked: ["■", "bad"], paused: ["‖", "quiet"], cancelling: ["…", "hold"],
	completed: ["✓", "good"], failed: ["✕", "bad"], cancelled: ["⊘", "quiet"], timed_out: ["◷", "hold"],
};
function mark(run) {
	const [sign, tone] = MARKS[run.status] || ["?", "quiet"];
	return el("span", { class: "mark " + tone, "data-sign": sign }, run.statusText);
}
function unsureMark(run) { return run.unsure && el("span", { class: "mark hold", "data-sign": "?" }, "結果は不明 (照会中)"); }
function lateMark(run) { return run.stalled && el("span", { class: "mark hold", "data-sign": "!" }, "滞留"); }

//操作の 1 段目。押すと、何が起きるかの文と 2 段目のボタンを出す
function askFirst(key, label, main) {
	return el("button", { type: "button", "data-key": key, class: main && "main", disabled: state.busy, on: () => { state.pending = key; render(); focusOn(key + ":go"); } }, label);
}
function confirmBox(key, sentence, label, run) {
	return el("div", { class: "confirm", role: "group", "aria-label": label + "の確認" }, el("p", {}, sentence),
		el("div", { class: "row" },
			el("button", { type: "button", class: "main", "data-key": key + ":go", disabled: state.busy, on: run }, label),
			el("button", { type: "button", "data-key": key + ":back", disabled: state.busy, on: () => { state.pending = null; render(); focusOn(key); } }, "やめる")));
}
function focusOn(key) { const found = document.querySelector('[data-key="' + CSS.escape(key) + '"]'); if (found) found.focus(); }

//送っている間は、全部のボタンを止める (二度押しを防ぐ)
async function send(path, body, done) {
	state.busy = true;
	render();
	try {
		const reply = await call(path, body);
		say(done(reply));
		state.pending = null;
	} catch (error) {
		if (error.code === "identity_required") state.asking = true;
		say(error.message, true);
	}
	state.busy = false;
	await load(true);
}
)JS";

//一覧
constexpr const char* kScriptHome = R"JS(
function decisionCard(d) {
	const key = d.id + "." + d.rev;
	const answer = (choice) => () => send("decisions/" + encodeURIComponent(d.id), { rev: d.rev, choice }, (r) => r.message + "。");
	const consequences = [el("li", {}, d.then.allow), el("li", {}, d.then.deny), el("li", {}, d.then.expire)];
	const card = el("article", { class: d.canAnswer ? "sheet mine" : "sheet", id: "d-" + d.id, tabindex: "-1" },
		el("p", { class: "soft" }, d.title, " (", el("a", { href: "#run=" + d.run }, "経過を見る"), ")"),
		el("h3", {}, d.command), el("p", {}, d.reason),
		el("dl", {}, el("dt", {}, "対象"), el("dd", {}, d.target), el("dt", {}, "期限"), el("dd", {}, deadline(d.expiresAt)),
			d.request.length > 0 && [el("dt", {}, "内容"), el("dd", {}, d.request.map((row) => el("div", {}, row.name + ": " + row.value)))],
			el("dt", {}, "答えると"), el("dd", {}, el("ul", { class: "plain" }, consequences))));
	if (!d.canAnswer) {
		card.append(el("p", { class: "soft" }, state.verified ? "あなたの役割では答えられません (要る役割: " + d.role + ")。" : "答えるには、本人の確認が要ります。"));
		return card;
	}
	const steps = {
		allow: [d.then.allow, "この内容で許可する", "allow"], deny: [d.then.deny, "拒否する", "deny"],
		cancel: ["この実行の取消を頼みます。すでに頼んだ作業は、止まったと確かめられるまで取消にはなりません。", "取消を頼む", "request-cancel"],
	};
	const chosen = Object.keys(steps).find((name) => state.pending === key + ":" + name);
	if (chosen) card.append(confirmBox(key + ":" + chosen, steps[chosen][0], steps[chosen][1], answer(steps[chosen][2])));
	else card.append(el("div", { class: "row" }, askFirst(key + ":allow", "許可", true), askFirst(key + ":deny", "拒否"),
		el("button", { type: "button", "data-key": key + ":hold", disabled: state.busy, on: answer("hold") }, "保留"), askFirst(key + ":cancel", "取消")));
	return card;
}

function runItem(run) {
	return el("li", {}, el("div", { class: "top" }, mark(run), unsureMark(run), lateMark(run), el("a", { href: "#run=" + run.id, "data-key": "run:" + run.id }, run.title)),
		el("div", {}, run.finishedAt ? run.stateText : (run.why && run.status !== "running" ? run.why : run.stateText)),
		run.needsPerson && el("div", {}, "すること: ", run.next || "経過を確かめてください"),
		el("div", { class: "soft" }, run.project, "・", run.flowSummary, "・", when(run.finishedAt || run.updatedAt)));
}
function runList(title, runs, empty) {
	return [el("h2", {}, title), runs.length > 0 ? el("ul", { class: "list" }, runs.map(runItem)) : el("p", { class: "soft" }, empty)];
}

function tokenForm() {
	const input = el("input", { type: "password", id: "token", autocomplete: "off", "data-key": "token" });
	const form = el("form", { class: "sheet" }, el("h3", {}, "本人の確認"),
		el("p", {}, el("label", { for: "token" }, "管理トークンを入れると、持ち主として答えられます。このタブを閉じるまで覚えます。")),
		el("div", { class: "row" }, input, el("button", { type: "submit", class: "main" }, "確認する")));
	form.addEventListener("submit", async (event) => {
		event.preventDefault();
		keepToken(input.value.trim());
		state.asking = false;
		await load(true);
		say(state.verified ? "本人と確かめられました。" : "このトークンでは本人と確かめられませんでした。", !state.verified);
		if (!state.verified) { keepToken(""); state.asking = true; render(); focusOn("token"); }
	});
	return form;
}

function home() {
	const mine = state.decisions.filter((d) => d.canAnswer);
	const others = state.decisions.filter((d) => !d.canAnswer);
	const running = state.runs.filter((run) => !run.finishedAt);
	const stuck = running.filter((run) => run.needsPerson || run.status === "paused");
	const out = [];
	if (!state.verified && (state.asking || others.length > 0)) out.push(tokenForm());
	out.push(el("h2", {}, "あなたが答えるもの"));
	if (mine.length > 0) out.push(...mine.map(decisionCard));
	else out.push(el("p", { class: "soft" }, "あなたの答えを待っているものはありません。"));
	if (others.length > 0) out.push(el("h2", {}, state.verified ? "ほかの人が答えるもの" : "答えを待っているもの"), ...others.map(decisionCard));
	out.push(...runList("止まっているもの", stuck, "止まっているものはありません。"),
		...runList("進行中", running.filter((run) => !stuck.includes(run)), "進行中のものはありません。"),
		...runList("最近終わったもの", state.runs.filter((run) => run.finishedAt), "終わったものはまだありません。"),
		lazy("metrics", "計測 (直近 7 日)", async () => figures(await call("metrics"))),
		lazy("services", "つながっているサービス", async () => servicesList((await call("services")).services)));
	return out;
}

//開いたときに読む折りたたみ
function lazy(key, title, read) {
	const place = el("div", {}, el("p", { class: "soft" }, "読み込んでいます。"));
	const box = el("details", { "data-open": key }, el("summary", {}, title), place);
	box.addEventListener("toggle", async () => {
		if (!box.open) return;
		try { place.replaceChildren(await read()); } catch (error) { place.replaceChildren(el("p", {}, error.message)); }
	});
	return box;
}
function figures(m) {
	const rows = [["始めた実行", m.runs.started], ["完了した実行", m.runs.completed], ["失敗した実行", m.runs.failed], ["取り消した実行", m.runs.cancelled], ["期限切れの実行", m.runs.timedOut],
		["依頼の成功", m.results.succeeded], ["依頼の失敗", m.results.failed], ["依頼の取消", m.results.cancelled], ["依頼の期限切れ", m.results.timedOut],
		["受け付けられなかった依頼", m.requests.notAccepted], ["依頼の出し直し", m.requests.reissued], ["失敗の後の再試行", m.requests.retried], ["結果の照会", m.requests.queries],
		["許可", m.decisions.allowed], ["拒否", m.decisions.denied], ["判断の期限切れ", m.decisions.expired],
		["答えるまでの時間 (中央)", m.personWait.count ? span(m.personWait.medianMs) : "なし"], ["答えるまでの時間 (最大)", m.personWait.count ? span(m.personWait.maxMs) : "なし"],
		["処理の時間 (中央)", m.processing.count ? span(m.processing.medianMs) : "なし"], ["処理の時間 (最大)", m.processing.count ? span(m.processing.maxMs) : "なし"],
		["止まった回数", Object.values(m.held).reduce((sum, n) => sum + n, 0)]];
	return el("div", {}, el("div", { class: "figures" }, rows.map(([name, value]) => el("div", {}, el("span", {}, name), el("b", {}, value)))),
		el("p", { class: "soft" }, "トークンと費用は計測していません。"));
}
function servicesList(services) {
	if (services.length === 0) return el("p", { class: "soft" }, "登録されたサービスはありません。");
	return el("ul", { class: "list" }, services.map((s) => el("li", {},
		el("div", { class: "top" }, el("span", { class: s.ready && !s.note ? "mark good" : "mark hold", "data-sign": s.ready && !s.note ? "✓" : "!" }, s.ready && !s.note ? "使える" : "使えない"), el("b", {}, s.service)),
		el("div", {}, s.summary), s.note && el("div", {}, s.note), s.problem && el("div", {}, s.problem))));
}
)JS";

//実行 1 件の経過と、読み直し
constexpr const char* kScriptDetail = R"JS(
const OPERATIONS = { Describe: "宣言の確認", Execute: "依頼", GetStatus: "状態の照会", GetResult: "結果の照会", Cancel: "取消の依頼", ReportEvent: "知らせ" };
const json = (value) => el("pre", { tabindex: "0" }, JSON.stringify(value, null, 2));
const more = (key, value) => el("details", { "data-open": key }, el("summary", {}, "詳しく"), json(value));

function runActions(run) {
	const base = "runs/" + encodeURIComponent(run.id) + "/";
	const key = "act:" + run.id + ":cancel";
	if (run.finishedAt || run.status === "cancelling") return null;
	if (state.pending === key) return confirmBox(key, "この実行の取消を頼みます。すでに頼んだ作業は、止まったと確かめられるまで取消にはなりません。", "取消を頼む", () => send(base + "cancel", {}, () => "取消を受け付けました。"));
	const button = (action, label, done) => el("button", { type: "button", "data-key": "act:" + run.id + ":" + action, disabled: state.busy, on: () => send(base + action, {}, () => done) }, label);
	return el("div", { class: "row" },
		run.needsPerson && run.reason !== "reauth" && !run.stalled && button("recheck", "確かめ直す", "確かめ直しています。"),
		run.reason === "reauth" && button("reauthenticate", "認証し直したので続ける", "続きを始めました。"),
		run.status === "paused" ? button("resume", "再開する", "再開しました。") : button("pause", "一時停止する", "一時停止しました。"), askFirst(key, "取り消す"));
}

function kickItem(kick) {
	return el("li", {}, el("div", { class: "top" }, el("b", {}, kick.actionText || kick.stateText), el("span", {}, kick.text), kick.attempt > 1 && el("span", { class: "soft" }, kick.attempt + " 回目の試行")),
		el("div", { class: "soft" }, kick.service, "・", when(kick.sentAt || kick.createdAt), kick.finishedAt && [" 〜 ", when(kick.finishedAt)]),
		kick.effectText && el("div", {}, "残った効果: " + kick.effectText), kick.agentSummary && el("div", {}, kick.agentSummary), kick.agentUnknown && el("div", {}, "不明: " + kick.agentUnknown),
		kick.answerPlace && el("div", {}, "答えの場所: " + kick.answerPlace),
		more("kick:" + kick.id, kick));
}
function traceItems(call) {
	const head = el("li", {}, el("div", { class: "top" }, when(call.at), el("b", {}, "Cc → " + call.service), el("span", {}, OPERATIONS[call.operation] || call.operation),
		el("span", {}, call.error ? "断られた" : call.observed ? "応答あり" : "応答なし (届いたかは不明)")),
		call.chainState !== "complete" && call.observed && el("div", { class: "soft" }, "この先の呼び出しは、全部は見えていません。"));
	const below = (call.below || []).map((b) => el("li", { class: "below" }, el("div", { class: "top" }, el("b", {}, b.from + " → " + b.to), el("span", {}, OPERATIONS[b.operation] || b.operation),
		el("span", {}, b.error ? "失敗" : b.observed ? "応答あり" : "応答なし")), b.redacted ? el("div", { class: "soft" }, "内容は伏せられています。") : el("div", {}, b.summary)));
	return [head, ...below];
}
function listOr(items, empty, ordered) { return items.length > 0 ? el(ordered ? "ol" : "ul", { class: "list" }, items) : el("p", { class: "soft" }, empty); }

function detail(d) {
	const run = d.run;
	const out = [el("p", {}, el("a", { href: "#", "data-key": "home" }, "一覧へ戻る")), state.asking && !state.verified && tokenForm(),
		el("section", { class: "sheet", id: "head", tabindex: "-1" }, el("div", { class: "top" }, mark(run), unsureMark(run), lateMark(run)), el("h3", {}, run.title),
			el("p", {}, run.stateText), !run.finishedAt && run.status !== "running" && run.why && el("p", {}, run.why + "。" + (run.next ? run.next + "。" : "")),
			run.message && run.reason !== "decision" && run.message !== run.stateText && el("p", {}, run.message),
			d.cancel && el("p", {}, "取消: " + d.cancel.text + (d.cancel.note ? " (" + d.cancel.note + ")" : "")),
			el("p", { class: "soft" }, run.project, "・", run.flowSummary, "・始めた時刻 ", when(run.createdAt)), runActions(run))];
	const open = state.decisions.filter((x) => x.run === run.id);
	if (open.length > 0) out.push(el("h2", {}, "答えを待っている判断"), ...open.map(decisionCard));
	out.push(el("h2", {}, "工程"), listOr(d.steps.map((s) => el("li", { class: s.current && "here", "aria-current": s.current && "step" },
		el("div", { class: "top" }, el("span", {}, s.text), el("span", { class: "soft" }, s.current ? (s.end ? "ここで終わった" : "いまここ") : s.visits > 0 ? "通った" + (s.visits > 1 ? " (" + s.visits + " 回)" : "") : "まだ")))), "", true));
	if (d.publication) {
		out.push(el("h2", {}, "公開の証跡"), d.publication.complete ? el("p", {}, "正規の公開まで確かめられています。")
			: listOr(d.publication.gaps.map((g) => el("li", {}, el("span", { class: g.kind === "contradiction" ? "mark bad" : "mark hold", "data-sign": g.kind === "contradiction" ? "✕" : "?" }, g.kind === "contradiction" ? "食い違い" : "未確認"), " ", g.message)), ""),
			more("publication", d.publication.record));
	}
	out.push(el("h2", {}, "サービスへの依頼"), listOr(d.kicks.map(kickItem), "まだ依頼は出ていません。", true),
		el("h2", {}, "呼び出しの経路"), listOr(d.trace.flatMap(traceItems), "まだ呼び出しはありません。", true),
		el("h2", {}, "履歴"), d.historyCut && el("p", { class: "soft" }, "古い履歴は省いています。"),
		listOr(d.history.map((h) => el("li", {}, el("div", { class: "top" }, when(h.at), el("span", {}, h.text)))), "", true),
		el("details", { "data-open": "raw" }, el("summary", {}, "詳しく (ID と機械名)"), json({ run, decisions: d.decisions, cancel: d.cancel, history: d.history, trace: d.trace })));
	return out.filter(Boolean);
}

function target() {
	const [name, id] = location.hash.slice(1).split("=");
	return { run: name === "run" && id ? decodeURIComponent(id) : null, decision: name === "decision" && id ? decodeURIComponent(id) : null };
}

//開いている折りたたみと、いまの焦点を保って描き直す
function render() {
	const active = document.activeElement;
	const key = active && active.dataset ? active.dataset.key : null;
	const opened = [...document.querySelectorAll("details[data-open]")].filter((d) => d.open).map((d) => d.dataset.open);
	const at = target();
	$("who").textContent = state.verified ? "本人と確かめられています" : "見るだけの状態です";
	$("main").replaceChildren(...(at.run && state.detail ? detail(state.detail) : home()));
	for (const box of document.querySelectorAll("details[data-open]")) box.open = opened.includes(box.dataset.open);
	if (key) focusOn(key);
}

let turn = 0;
async function load(force) {
	const mine = ++turn;
	try {
		const at = target();
		const [runs, decisions, found] = await Promise.all([call("runs?limit=30"), call("decisions"), at.run ? call("runs/" + encodeURIComponent(at.run)) : null]);
		if (mine !== turn) return;
		const seen = JSON.stringify([runs, decisions, found]);
		if (seen === state.seen && !force) return;
		Object.assign(state, { runs: runs.runs, decisions: decisions.decisions, verified: decisions.viewer.verified, detail: found, seen });
		render();
	} catch (error) {
		if (mine === turn) { say(error.message, true); if (!state.seen) $("main").replaceChildren(el("p", {}, "読み込めませんでした。 ", el("a", { href: "/ana" }, "一覧を開き直す"))); }
	}
}

async function arrive() {
	state.pending = null;
	state.detail = null;
	await load(true);
	const at = target();
	if (at.run) { const head = $("head"); if (head) head.focus(); window.scrollTo(0, 0); }
	if (at.decision) {
		const card = $("d-" + at.decision);
		if (card) { card.scrollIntoView({ block: "center" }); card.focus(); } else say("この判断は、もう答えを待っていません。");
	}
}
window.addEventListener("hashchange", () => { say(""); arrive(); });
//文字を入れている間は描き直さない
setInterval(() => { if (!document.hidden && !state.busy && !(document.activeElement && document.activeElement.tagName === "INPUT")) load(false); }, 10000);
arrive();
)JS";

} // namespace

std::string workflow_html(const std::string& nonce, const web::Screens& screens, bool live) {
	std::string out = "<!doctype html><html lang=\"ja\"><head><meta charset=\"utf-8\">"
					  "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\"><title>ワークフロー — Concordia</title>";
	out += "<style nonce=\"" + nonce + "\">" + kStyle + std::string(web::screen_bar_style());
#include "studio_style.inc"
	out += "</style></head><body>" + web::screen_bar(web::Screen::workflows, screens) + "<main id=\"studio\"></main><dialog></dialog><script nonce=\"" + nonce + "\">" + kElements + "const cc = " + (live ? "true" : "false") + ";\n";
#include "studio_script.inc"
	if (live) {
#include "studio_live.inc"
	} else out += "let mode = 'sample';\ndraw();\n";
	return out + "</script></body></html>";
}

std::string page_html(const std::string& nonce, const web::Screens& screens) {
	std::string out = "<!doctype html>\n<html lang=\"ja\">\n<head>\n<meta charset=\"utf-8\">\n"
					  "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n<title>運営 — Concordia</title>\n";
	out += "<style nonce=\"" + nonce + "\">" + kStyle + ":root{--screens-width:56rem}" + std::string(web::screen_bar_style()) + "</style>\n</head>\n<body>" + web::screen_bar(web::Screen::operations, screens) + kBody;
	out += "<script nonce=\"" + nonce + "\">" + kElements + kScriptBase + kScriptHome + kScriptDetail + "</script>\n</body>\n</html>\n";
	return out;
}

} // namespace concordia::ana::surface
