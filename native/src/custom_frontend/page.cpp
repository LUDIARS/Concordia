// Domain: custom-frontend
// @spec カスタマイズドフロントエンド / 4. つなぐ前の確かめと、管理者の画面
// GET /fronts の画面。データは入れず、中身は画面が GET /v1/admin/fronts から読む。文字は全部 textContent で置く。
#include "custom_frontend/screens.hpp"
#include "web/screen_bar.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::custom_frontend {

namespace {

constexpr const char* kStyle = R"CSS(
:root{color-scheme:light dark;--ground:#f4f5f2;--sheet:#fff;--ink:#1c2326;--soft:#566166;--line:#d3d8d6;--act:#0b5c6b;--on:#fff;--wash:#e3eff1;--bad:#a32a1d;--hold:#8a5300;--holdwash:#fbefd9}
@media(prefers-color-scheme:dark){:root{--ground:#14191b;--sheet:#1d2427;--ink:#e8ecea;--soft:#a3aeb1;--line:#374246;--act:#7cc7d6;--on:#0c2127;--wash:#213a41;--bad:#f29a8d;--hold:#ecbb6a;--holdwash:#3a2f1b}}
*{box-sizing:border-box;min-width:0}
body{margin:0;background:var(--ground);color:var(--ink);font:16px/1.6 system-ui,"Hiragino Sans","Noto Sans JP","Yu Gothic UI",Meiryo,sans-serif;line-break:strict;overflow-wrap:anywhere}
main{max-width:72rem;margin:0 auto;padding:16px 16px 64px}
h1{font-size:1.5rem;line-height:1.25;margin:8px 0 4px}h2{font-size:1.15rem;margin:32px 0 8px}h3{font-size:1rem;margin:0}
p{margin:4px 0}.soft{color:var(--soft);font-size:.875rem}a{color:var(--act)}
#note{border:2px solid var(--bad);border-radius:6px;padding:8px 12px;margin:12px 0}#note:empty{display:none}#note.ok{border-color:var(--act)}
button{font:inherit;min-height:44px;padding:4px 14px;border:1px solid var(--line);border-radius:6px;background:var(--sheet);color:var(--ink);cursor:pointer}
button.go{background:var(--act);border-color:var(--act);color:var(--on);font-weight:700}button.bad{color:var(--bad)}button:disabled{opacity:.55;cursor:default}
:focus-visible{outline:3px solid var(--act);outline-offset:2px}[hidden]{display:none!important}
ul{list-style:none;margin:0;padding:0}.list{background:var(--sheet);border:1px solid var(--line);border-radius:12px;overflow:hidden}.list>li{padding:12px 14px}.list>li+li{border-top:1px solid var(--line)}
.row{display:flex;flex-wrap:wrap;gap:8px 16px;align-items:center;justify-content:space-between}.row>div:first-child{flex:1 1 20rem}.acts{display:flex;flex-wrap:wrap;gap:8px}
.tag{display:inline-block;font-size:.8125rem;border:1px solid var(--line);border-radius:4px;padding:0 6px;margin-inline-start:6px;color:var(--soft)}
.live{color:var(--act);font-weight:700}.wait{color:var(--hold);font-weight:700}.off{color:var(--soft)}
form{display:grid;gap:12px;background:var(--sheet);border:1px solid var(--line);border-radius:12px;padding:16px;max-width:44rem}
label{display:grid;gap:4px}label.line{display:flex;gap:8px;align-items:center;min-height:32px}input[type=text],select{font:inherit;min-height:44px;padding:4px 10px;border:1px solid var(--line);border-radius:6px;background:var(--ground);color:var(--ink);width:100%}input[type=checkbox]{width:20px;height:20px;flex:none}
fieldset{border:1px solid var(--line);border-radius:6px;margin:0;padding:8px 12px;display:grid;grid-template-columns:repeat(auto-fill,minmax(15rem,1fr));gap:0 12px}
pre{background:var(--ground);border:1px solid var(--line);border-radius:6px;padding:10px;overflow:auto;max-height:24rem;font:.8125rem/1.5 ui-monospace,Consolas,monospace;white-space:pre-wrap}
summary{cursor:pointer;min-height:44px;display:flex;align-items:center;color:var(--act)}code{font:.875rem ui-monospace,Consolas,monospace}
)CSS";

constexpr const char* kBody = R"HTML(<main>
<h1>個人の画面</h1>
<p class="soft">各自が Artifacts や Sites に置いた Cc の画面です。ここで確かめた画面だけが、Cc につながります。</p>
<div id="note" role="status"></div>
<h2>つながっている画面 <span id="count"></span></h2><ul class="list" id="connections"></ul>
<h2>登録された画面</h2><ul class="list" id="fronts"></ul>
<details id="adding"><summary>画面を登録する</summary><form id="form">
<label>名前<input type="text" name="name" maxlength="60" required></label>
<label>種類<select name="kind"><option value="artifact">Artifact（Claude のコネクタからつなぐ）</option><option value="relay">サーバ側のある画面（Sites など。サーバ側からつなぐ）</option><option value="site">静的な画面（ブラウザから直接つなぐ）</option></select></label>
<label data-web hidden>発信元<input type="text" name="origin" placeholder="https://example.com"></label>
<label data-web hidden>ログインの戻り先<input type="text" name="redirect" placeholder="https://example.com/callback"></label>
<div><p>使わせる範囲</p><fieldset id="grants"></fieldset></div>
<label class="line"><input type="checkbox" name="shared">ほかの owner と admin も使えるようにする</label>
<div><button class="go">登録して承認を待つ</button></div></form></details>
<h2>ワークフローの下書き</h2><ul class="list" id="drafts"></ul>
<h2>資格を持つ人</h2><ul class="list" id="people"></ul>
<details><summary>終わった接続</summary><ul class="list" id="ended"></ul></details>
<details><summary>Artifact からつなぐための値</summary><p>Claude にコネクタを足す時に使います。</p><p>URL: <code id="curl"></code></p><p>OAuth の client ID: <code id="cid"></code></p></details>
</main>)HTML";

constexpr const char* kScript = R"JS("use strict";
const $ = (id) => document.getElementById(id);
const KIND = { artifact: "Artifact", site: "静的な画面", relay: "サーバ側のある画面" };
const STATE = { live: ["知らせを受信中", "live"], recent: ["最近使った", "live"], idle: ["しばらく使っていない", "off"] };
const REASON = { disconnected: "管理者が切断", front_stopped: "画面を停止", person_revoked: "人の資格を取り消し", closed: "画面が終了", idle: "使われず終了", replaced: "開き直しで入れ替え", expired: "資格の期限切れ", signed_out: "画面がログアウト", refresh_reused: "古い資格が使われたので停止", key_replaced: "鍵を作り直した" };
const WRONG = { cernere_login_required: "公開ホストで Cernere にログインした人だけができます。", invalid_name: "名前は 1 から 60 文字です。", invalid_grants: "使わせる範囲を 1 つ以上選んでください。", invalid_origin: "発信元は https:// から始まる、道の付かない URL です。", invalid_redirect: "戻り先は、発信元と同じ場所の URL です。問い合わせや # は付けられません。",
	too_many_fronts: "登録できる数を超えています。", not_found_or_done: "もう終わっているか、見つかりません。", has_problems: "直す所がある定義なので、採用できません。" };
let data = null;
function el(tag, more, ...inside) {
	const out = document.createElement(tag);
	for (const [name, value] of Object.entries(more || {})) name === "class" ? out.className = value : name.startsWith("on") ? out.addEventListener(name.slice(2), value) : out.setAttribute(name, value);
	out.append(...inside.filter((x) => x !== null && x !== undefined && x !== false));
	return out;
}
const when = (text) => text ? new Date(text).toLocaleString("ja-JP", { month: "numeric", day: "numeric", hour: "2-digit", minute: "2-digit" }) : "なし";
function say(text, ok) { $("note").textContent = text; $("note").className = ok ? "ok" : ""; }
async function send(path, body) {
	const response = await fetch("/v1/admin/fronts" + path, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body || {}) });
	const answer = await response.json().catch(() => ({}));
	if (!response.ok) throw new Error(WRONG[answer.error] || answer.message || "できませんでした (" + (answer.error || response.status) + ")");
	return answer;
}
function act(label, path, body, done, ask, look) {
	return el("button", { type: "button", class: look || "", onclick: async (event) => {
		if (ask && !confirm(ask)) return;
		event.target.disabled = true;
		try {
			const answer = await send(path, body);
			say(typeof done === "function" ? done(answer) : done, true);
			await load();
		} catch (error) { say(error.message); event.target.disabled = false; }
	} }, label);
}
function fill(id, rows, none) { $(id).replaceChildren(...(rows.length ? rows : [el("li", { class: "soft" }, none)])); }
const row = (text, acts) => el("li", {}, el("div", { class: "row" }, el("div", {}, ...text), el("div", { class: "acts" }, ...acts)));
const line = (...text) => el("p", { class: "soft" }, ...text);
function show() {
	const on = Boolean(data.me);
	$("count").textContent = data.connections.length + " 件";
	fill("connections", data.connections.map((c) => row([
		el("h3", {}, c.name, el("span", { class: "tag" }, KIND[c.kind]), c.selfDeclared && el("span", { class: "tag" }, "自己申告")),
		el("p", {}, el("span", { class: STATE[c.state][1] }, STATE[c.state][0]), "　利用者 " + c.user),
		line("つないだ時刻 " + when(c.connectedAt) + "、最後の通信 " + when(c.lastSeenAt) + (c.page ? "、画面の版 " + c.page : "")),
		c.origin && line("発信元 " + c.origin), line("許可 " + c.grants.join("、"))],
		on ? [act("切断", "/connections/" + encodeURIComponent(c.id) + "/disconnect", {}, "切断しました。画面はつなぎ直せます。")] : [])), "いまつながっている画面はありません。");
	fill("fronts", data.fronts.map((f) => {
		const at = "/" + encodeURIComponent(f.id), mine = f.owner === data.me;
		const acts = [];
		if (on && f.state !== "approved") acts.push(act("承認する", at + "/approve", {}, "承認しました。", "「" + f.name + "」に、次の範囲を許します。\n" + f.grants.join("\n"), "go"));
		if (on && f.state === "approved" && f.kind === "relay" && mine) acts.push(act(f.keyed ? "鍵を作り直す" : "鍵を作る", at + "/key", {}, (answer) => "画面のサーバ側の秘密の値に入れてください。ここでしか見られません。 " + answer.key, f.keyed ? "前の鍵でつないだ画面は全部切れます。作り直しますか。" : ""));
		if (on && f.state !== "stopped") acts.push(act(f.state === "waiting" ? "断る" : "画面を止める", at + "/stop", {}, "止めました。", "この画面の接続を全部切り、つなぎ直しも断ります。", "bad"));
		return row([el("h3", {}, f.name, el("span", { class: "tag" }, KIND[f.kind]), f.shared && el("span", { class: "tag" }, "みんなで使う")),
			el("p", {}, el("span", { class: f.state === "approved" ? "live" : f.state === "waiting" ? "wait" : "off" }, { approved: "承認済み", waiting: "承認待ち", stopped: "停止" }[f.state]), "　持ち主 " + f.owner),
			line("ID ", el("code", {}, f.id)), f.origin && line("発信元 " + f.origin + "、戻り先 " + f.redirect), line("許可 " + f.grants.join("、"))], acts);
	}), "まだ登録がありません。");
	fill("drafts", data.drafts.map((d) => {
		const at = "/drafts/" + encodeURIComponent(d.id), open = d.state === "open";
		return el("li", {}, el("div", { class: "row" }, el("div", {}, el("h3", {}, String(d.body.title || "名前なし"), el("span", { class: "tag" }, { open: "採用待ち", adopted: "採用済み", declined: "見送り" }[d.state])),
			line((d.name || "消えた画面") + " から " + d.user + " が " + when(d.createdAt) + " に出した物。プロジェクト " + String(d.body.project || "なし")),
			open && d.problems > 0 && el("p", { class: "wait" }, "直す所が " + d.problems + " 件あります。"), d.uid && line("ワークフロー " + d.uid + " の版 " + d.rev + "。動かす版は「ワークフロー」の画面で選びます。")),
			el("div", { class: "acts" }, ...(on && open ? [act("採用する", at + "/adopt", {}, "新しい版として保存しました。まだ動いていません。", "中身を見ましたか。あなたの名前で、新しい版として保存します。", "go"), act("見送る", at + "/decline", {}, "見送りました。")] : []))),
			el("details", {}, el("summary", {}, "定義を見る"), el("pre", {}, JSON.stringify(d.body, null, 2))));
	}), "下書きはありません。");
	fill("people", data.people.map((p) => row([el("h3", {}, p.user), line("使える資格 " + p.passes + " 件、最後に更新 " + when(p.lastUsedAt))],
		on ? [act("資格を取り消す", "/people/revoke", { user: p.user }, "取り消しました。", "この人の接続と資格を全部終わらせます。", "bad")] : [])), "いません。");
	fill("ended", data.ended.map((c) => el("li", {}, el("p", {}, (c.name || "消えた画面") + "　" + c.user), line(when(c.connectedAt) + " から " + when(c.endedAt) + " まで。" + (REASON[c.reason] || c.reason || "")))), "ありません。");
	$("curl").textContent = data.connector.url;
	$("cid").textContent = data.connector.clientId;
	$("adding").hidden = !on;
	if (!$("grants").childElementCount) $("grants").append(...data.grants.map((g) => el("label", { class: "line" }, el("input", { type: "checkbox", name: "grant", value: g }), g)));
}
let busy = false;
async function load() {
	if (busy) return;
	busy = true;
	try {
		const response = await fetch("/v1/admin/fronts");
		if (response.status === 403) {
        say("ログイン済みです。登録情報を表示するには、別途 Cc の読み取り承認が必要です。");
        return;
    }
    if (!response.ok) throw new Error("読めませんでした (" + response.status + ")");
		data = await response.json();
		//定義を開いて読んでいる間は、閉じてしまわないように置き換えない
		if (!document.querySelector("#drafts details[open]")) show();
	} catch (error) { say(error.message); } finally { busy = false; }
}
const form = $("form");
form.elements.kind.addEventListener("change", () => { for (const item of form.querySelectorAll("[data-web]")) { item.hidden = form.elements.kind.value === "artifact"; } });
form.addEventListener("submit", async (event) => {
	event.preventDefault();
	const web = form.elements.kind.value !== "artifact";
	try {
		await send("", { name: form.elements.name.value, kind: form.elements.kind.value, shared: form.elements.shared.checked, origin: web ? form.elements.origin.value.trim() : "", redirect: web ? form.elements.redirect.value.trim() : "", grants: [...form.querySelectorAll("[name=grant]:checked")].map((x) => x.value) });
		form.reset();
		form.elements.kind.dispatchEvent(new Event("change"));
		say("登録しました。承認されると、つなげます。", true);
		await load();
	} catch (error) { say(error.message); }
});
load();
setInterval(() => { if (!document.hidden) load(); }, 15000);
)JS";

std::string sha(const std::string& text) { return "'sha256-" + lapilli::crypto::base64_encode(lapilli::crypto::sha256_raw(text)) + "'"; }
std::string style() { return std::string(kStyle) + std::string(web::screen_bar_style()); }

} // namespace

std::string fronts_page(bool loops, bool operations, bool joins) {
	return "<!doctype html>\n<html lang=\"ja\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>個人の画面</title><style>" + style() + "</style></head><body>" +
		web::screen_bar(web::Screen::fronts, {.loops = loops, .operations = operations, .fronts = true, .joins = joins}) + kBody + "<script>" + kScript + "</script></body></html>\n";
}

std::string fronts_policy() {
	static const auto kPolicy = "default-src 'none'; script-src " + sha(kScript) + "; style-src " + sha(style()) + "; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'";
	return kPolicy;
}

} // namespace concordia::custom_frontend
