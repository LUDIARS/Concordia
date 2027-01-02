// Domain: federation-join
// @spec 拠点からの接続の申請 / 5. 認める画面
// GET /joins の画面。データは入れず、中身は画面が GET /v1/admin/federation-joins から読む。文字は全部 textContent で置く。
#include "federation_join/screens.hpp"
#include "web/screen_bar.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::federation_join {

namespace {

constexpr const char* kStyle = R"CSS(
:root{color-scheme:light dark;--ground:#f4f5f2;--sheet:#fff;--ink:#1c2326;--soft:#566166;--line:#d3d8d6;--act:#0b5c6b;--on:#fff;--wash:#e3eff1;--bad:#a32a1d;--hold:#8a5300}
@media(prefers-color-scheme:dark){:root{--ground:#14191b;--sheet:#1d2427;--ink:#e8ecea;--soft:#a3aeb1;--line:#374246;--act:#7cc7d6;--on:#0c2127;--wash:#213a41;--bad:#f29a8d;--hold:#ecbb6a}}
*{box-sizing:border-box;min-width:0}
body{margin:0;background:var(--ground);color:var(--ink);font:16px/1.6 system-ui,"Hiragino Sans","Noto Sans JP","Yu Gothic UI",Meiryo,sans-serif;line-break:strict;overflow-wrap:anywhere}
main{max-width:72rem;margin:0 auto;padding:16px 16px 64px}
h1{font-size:1.5rem;line-height:1.25;margin:8px 0 4px}h2{font-size:1.15rem;margin:32px 0 8px}h3{font-size:1rem;margin:0}
p{margin:4px 0}.soft{color:var(--soft);font-size:.875rem}
#note{border:2px solid var(--bad);border-radius:6px;padding:8px 12px;margin:12px 0}#note:empty{display:none}#note.ok{border-color:var(--act)}
button{font:inherit;min-height:44px;padding:4px 14px;border:1px solid var(--line);border-radius:6px;background:var(--sheet);color:var(--ink);cursor:pointer}
button.go{background:var(--act);border-color:var(--act);color:var(--on);font-weight:700}button.bad{color:var(--bad)}button:disabled{opacity:.55;cursor:default}
:focus-visible{outline:3px solid var(--act);outline-offset:2px}[hidden]{display:none!important}
ul{list-style:none;margin:0;padding:0}.list{background:var(--sheet);border:1px solid var(--line);border-radius:12px;overflow:hidden}.list>li{padding:14px}.list>li+li{border-top:1px solid var(--line)}
.row{display:flex;flex-wrap:wrap;gap:8px 16px;align-items:center;justify-content:space-between}.row>div:first-child{flex:1 1 20rem}.acts{display:flex;flex-wrap:wrap;gap:8px;align-items:end}
.live{color:var(--act);font-weight:700}.wait{color:var(--hold);font-weight:700}.off{color:var(--soft)}
label{display:grid;gap:4px;font-size:.875rem}input{font:inherit;min-height:44px;width:11rem;padding:4px 10px;border:1px solid var(--line);border-radius:6px;background:var(--ground);color:var(--ink);text-transform:uppercase;letter-spacing:.08em}
code{font:.875rem ui-monospace,Consolas,monospace}summary{cursor:pointer;min-height:44px;display:flex;align-items:center;color:var(--act)}
)CSS";

constexpr const char* kBody = R"HTML(<main>
<h1>接続の申請</h1>
<p class="soft">クラウドなどで動く Nexus が、この Cc につなぎたいと言ってきた時に、ここで認めます。認めるまで、その Nexus には何も渡りません。</p>
<p class="wait" id="only" hidden>認める・断る・取り消すのは、この Cc を最初に Cernere につないだ本人だけができます。今のログインでは、見ることだけができます。</p>
<div id="note" role="status"></div>
<h2>答えを待っている申請</h2><ul class="list" id="waiting"></ul>
<h2>認めた拠点</h2><ul class="list" id="sites"></ul>
<details><summary>終わった申請</summary><ul class="list" id="ended"></ul></details>
<p class="soft">つなぐ先: <code id="url"></code></p>
</main>)HTML";

constexpr const char* kScript = R"JS("use strict";
const $ = (id) => document.getElementById(id);
const SCOPE = { connect: "つなぐことだけ。作業は受け取れず、ほかの拠点や管理の情報も読めない" };
const ENDED = { denied: "断った", cancelled: "申請した側がやめた", expired: "期限切れ", unused: "渡した後つながらず、取り消した", replaced: "新しい申請に替わった", revoked: "取り消した" };
const WRONG = { cernere_login_required: "公開ホストで Cernere にログインした owner か admin だけができます。", other_organization: "この Cc の組織の owner か admin だけができます。", owner_only: "この Cc を最初に Cernere につないだ本人だけができます。", wrong_code: "確認の番号が違います。Nexus の側に出ている番号と見比べてください。", site_taken: "同じ名前の拠点が、別の方法で登録してあります。この申請は認められません。", not_found_or_done: "もう終わっています。" };
let data = null;
function el(tag, more, ...inside) {
	const out = document.createElement(tag);
	for (const [name, value] of Object.entries(more || {})) name === "class" ? out.className = value : name.startsWith("on") ? out.addEventListener(name.slice(2), value) : out.setAttribute(name, value);
	out.append(...inside.filter((x) => x !== null && x !== undefined && x !== false));
	return out;
}
const when = (text) => text ? new Date(text).toLocaleString("ja-JP", { month: "numeric", day: "numeric", hour: "2-digit", minute: "2-digit" }) : "なし";
const line = (...text) => el("p", { class: "soft" }, ...text);
function say(text, ok) { $("note").textContent = text; $("note").className = ok ? "ok" : ""; }
async function send(id, verb, body) {
	const response = await fetch("/v1/admin/federation-joins/" + encodeURIComponent(id) + "/" + verb, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body || {}) });
	const answer = await response.json().catch(() => ({}));
	if (!response.ok) throw new Error(WRONG[answer.error] || "できませんでした (" + (answer.error || response.status) + ")");
}
function act(label, look, ask, done, run) {
	return el("button", { type: "button", class: look, onclick: async (event) => {
		if (ask && !confirm(ask)) return;
		event.target.disabled = true;
		try { await run(); say(done, true); await load(true); } catch (error) { say(error.message); event.target.disabled = false; }
	} }, label);
}
function fill(id, rows, none) { $(id).replaceChildren(...(rows.length ? rows : [el("li", { class: "soft" }, none)])); }
const about = (j) => [el("h3", {}, j.name), line("拠点の名前 ", el("code", {}, j.siteId), (j.platform ? "、" + j.platform : "") + (j.version ? "、" + j.version : ""))];
function show() {
	const on = Boolean(data.decides);
	$("only").hidden = on || !data.me;
	fill("waiting", data.joins.filter((j) => j.state === "pending").map((j) => {
		const code = el("input", { type: "text", maxlength: "12", autocomplete: "off", spellcheck: "false", "data-code": j.id });
		return el("li", {}, el("div", { class: "row" }, el("div", {}, ...about(j), el("p", {}, "任せる範囲: " + (SCOPE[j.scope] || j.scope)), data.organization && line("組織 " + data.organization),
			line("申請 " + when(j.createdAt) + "、期限 " + when(j.expiresAt)), j.replaces && el("p", { class: "wait" }, "この拠点はもうつながっています。認めると、前の資格は使えなくなります。"), j.taken && el("p", { class: "wait" }, WRONG.site_taken)),
			el("div", { class: "acts" }, ...(on ? [!j.taken && el("label", {}, "Nexus の側に出ている番号", code), !j.taken && act("認める", "go", "", "認めました。Nexus が自分で受け取って、つなぎ直します。", () => send(j.id, "approve", { code: code.value })), act("断る", "bad", "", "断りました。", () => send(j.id, "deny"))] : []))));
	}), "ありません。");
	fill("sites", data.joins.filter((j) => j.state === "approved" || j.state === "claimed").map((j) => {
		const state = j.state === "approved" ? ["受け取りを待っています", "wait"] : j.connected ? ["つながっています", "live"] : j.firstConnectedAt ? ["切れています", "off"] : ["初めての接続を待っています", "wait"];
		return el("li", {}, el("div", { class: "row" }, el("div", {}, ...about(j), el("p", {}, el("span", { class: state[1] }, state[0]), j.connected ? "　作業の空き " + (j.capacity === null ? "まだ申告がない" : j.capacity) : ""),
			line("任せた範囲: " + (SCOPE[j.scope] || j.scope)), line("認めた人 " + j.decidedBy + "、" + when(j.decidedAt) + (j.expiresAt ? "、期限 " + when(j.expiresAt) : ""))),
			el("div", { class: "acts" }, on && act("取り消す", "bad", "この拠点の接続を切り、資格を使えなくします。つなぎ直すには、もう一度申請が要ります。", "取り消しました。", () => send(j.id, "revoke")))));
	}), "ありません。");
	fill("ended", data.joins.filter((j) => ENDED[j.state]).map((j) => el("li", {}, el("p", {}, j.name + "　", el("code", {}, j.siteId)), line(ENDED[j.state] + "、" + when(j.endedAt) + (j.endedBy ? "、" + j.endedBy : "")))), "ありません。");
	$("url").textContent = data.url;
}
let busy = false;
async function load(now) {
	//番号を打っている間は、消してしまわないように置き換えない
	if (busy || (!now && [...document.querySelectorAll("[data-code]")].some((x) => x.value || x === document.activeElement))) return;
	busy = true;
	try {
		const response = await fetch("/v1/admin/federation-joins");
		if (!response.ok) throw new Error("読めませんでした (" + response.status + ")");
		data = await response.json();
		show();
	} catch (error) { say(error.message); } finally { busy = false; }
}
load();
setInterval(() => { if (!document.hidden) load(); }, 5000);
)JS";

constexpr const char* kCheck = R"JS(
for (const section of document.querySelectorAll("[data-join]")) {
    const id = section.dataset.join;
    const start = section.querySelector("button[data-start]");
    const link = section.querySelector("a");
    const finish = section.querySelector("button[data-finish]");
    const input = section.querySelector("input");
    const note = section.querySelector("[role=status]");
    let approvalId = "";
    async function send(begin) {
        const code = input.value.trim();
        if (!begin && (!approvalId || !code)) { note.textContent = "Nexus の確認番号を入力してください。"; return; }
        start.disabled = finish.disabled = true;
        input.value = "";
        link.hidden = true;
        note.textContent = "確認中…";
        try {
            const body = begin ? {action:"begin", id} : {action:"approve", id, approvalId, code};
            const res = await fetch("/joins", {method:"POST", mode:"same-origin", redirect:"error", cache:"no-store",
                headers:{"content-type":"application/json"}, body:JSON.stringify(body)});
            if (!res.ok) throw Error();
            const data = await res.json();
            if (begin) {
                const url = new URL(data.url);
                if (url.protocol !== "https:" || !/^\?approvalId=[a-f0-9]{64}$/.test(url.search)) throw Error();
                approvalId = url.searchParams.get("approvalId");
                link.href = url.href;
                link.hidden = false;
                note.textContent = "Cr で申請 ID と対象を確認し、パスキーで本人確認した後、この画面に戻ってください。";
                section.querySelector("[data-decision]").hidden = false;
                start.disabled = finish.disabled = false;
                link.focus();
            } else if (data.ok === true) {
                section.textContent = "承認しました。Nexus の受け取りを待っています。";
            } else throw Error();
        } catch {
            approvalId = "";
            section.querySelector("[data-decision]").hidden = true;
            start.disabled = false;
            note.textContent = "承認を確認できません。申請を更新し、承認待ちなら本人確認からやり直してください。";
        }
    }
    start.onclick = () => send(true);
    finish.onclick = () => send(false);
}
)JS";

std::string sha(const std::string& text) { return "'sha256-" + lapilli::crypto::base64_encode(lapilli::crypto::sha256_raw(text)) + "'"; }
std::string style() { return std::string(kStyle) + std::string(web::screen_bar_style()); }

} // namespace

lapilli::http::ServerResponse pending_page(const std::vector<PendingView>& rows, bool interactive) {
	const auto html = [](const std::string& text) {
		std::string safe;
		for (const char c : text) {
			if (c == '"') safe += "&quot;";
			else if (c == '<') safe += "&lt;";
			else if (c == '>') safe += "&gt;";
			else if (c == '&') safe += "&amp;";
			else safe += c;
		}
		return safe;
	};
	std::string page = "<!doctype html><html lang=\"ja\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
		"<title>接続の申請</title><style>" + style() + "</style></head><body><main><h1>Nexus の接続申請</h1>"
		"<p>本人専用です。承認には申請ごとのパスキー再認証と、Nexus 側の確認番号が必要です。" +
		std::string(interactive ? "身に覚えのない申請は承認しないでください。" : "この画面では番号を入力できません。") +
		"</p><h2>承認待ち</h2><ul class=\"list\">";
	if (rows.empty()) page += "<li>期限内の接続申請はありません。</li>";
	for (const auto& row : rows) {
		page += "<li><h3><bdi>" + html(row.name) + "</bdi></h3><p>拠点 <code>" + html(row.site_id) +
			"</code>　<bdi>" + html(row.platform) + " " + html(row.version) + "</bdi></p>"
			"<p>接続のみ・作業の委託なし</p><p>期限（UTC） " + shared::format_iso_ms(row.expires_at) + "</p>";
		if (row.replaces) page += "<p class=\"wait\">同名の拠点が接続済みです。承認後に資格が入れ替わります。</p>";
		if (interactive) {
			page += "<section data-join=\"" + html(row.id) + "\"><p>申請 ID <code>" + html(row.id) + "</code></p>"
				"<button type=\"button\" data-start>本人確認を準備</button> "
				"<a hidden target=\"_blank\" rel=\"noopener noreferrer\">Cr で本人確認（新しいタブ）</a>"
				"<p role=\"status\"></p><div hidden data-decision><label>Nexus の確認番号"
				"<input type=\"password\" maxlength=\"40\" autocomplete=\"off\" spellcheck=\"false\"></label>"
				"<button class=\"go\" type=\"button\" data-finish>この接続だけを承認</button></div></section>";
		}
		page += "</li>";
	}
	page += "</ul>";
	if (interactive) page += std::string("<script>") + kCheck + "</script>";
	page += "<p><a href=\"/joins\">更新する</a>　<a href=\"/fronts\">戻る</a></p></main></body></html>";
	auto out = lapilli::http::ServerResponse::text(200, page, "text/html; charset=utf-8");
	out.headers.emplace_back("cache-control", "private, no-store");
	out.headers.emplace_back("content-security-policy", "default-src 'none'; " + (interactive ? "script-src " + sha(kCheck) + "; connect-src 'self'; " : std::string{}) + "style-src " + sha(style()) + "; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
	out.headers.emplace_back("referrer-policy", "no-referrer");
	out.headers.emplace_back("x-content-type-options", "nosniff");
	return out;
}

std::string joins_page(bool loops, bool operations, bool fronts) {
	return "<!doctype html>\n<html lang=\"ja\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>接続の申請</title><style>" + style() + "</style></head><body>" +
		web::screen_bar(web::Screen::joins, {.loops = loops, .operations = operations, .fronts = fronts, .joins = true}) + kBody + "<script>" + kScript + "</script></body></html>\n";
}

std::string joins_policy() {
	static const auto kPolicy = "default-src 'none'; script-src " + sha(kScript) + "; style-src " + sha(style()) + "; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'";
	return kPolicy;
}

} // namespace concordia::federation_join
