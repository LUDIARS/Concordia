// Domain: custom-frontend
// @implements SPEC-CC-CUSTOM-FRONTEND-SCREENS
#include "custom_frontend/screens.hpp"

#include "http/admin_guard.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <array>
#include <expected>

namespace concordia::custom_frontend {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::string_view kRoot = "/v1/admin/fronts";
constexpr std::string_view kAuthorize = "/fronts/authorize";
constexpr std::int64_t kRecentMs = 90'000;	//Artifact は 30 秒ごとに読む
constexpr std::int64_t kEndedShown = 20;
constexpr std::size_t kMaxState = 1'000;

ServerResponse answer_json(int status, const Json& body) {
	auto out = http::json_response(status, body);
	lapilli::http::set_header(out.headers, "cache-control", "private, no-store");
	return out;
}
ServerResponse told(const Answer& answer) { return answer_json(answer.status, answer.body); }

std::string escaped(std::string_view text) {
	std::string out;
	for (const char c : text) {
		switch (c) {
		case '&': out += "&amp;"; break;
		case '<': out += "&lt;"; break;
		case '>': out += "&gt;"; break;
		case '"': out += "&quot;"; break;
		case '\'': out += "&#39;"; break;
		default: out += c;
		}
	}
	return out;
}

//Cookie だけで動く人なので、同じオリジンの画面からの送信だけを、その人の操作とする (http/worker_token_routes と同じ線引き)
std::expected<std::string, Answer> signed_in(const ServerRequest& request, const http::RequestContext& context) {
	if (context.client || context.assistant) return std::unexpected(refused(403, "human_only"));
	if (!context.public_side || !context.web_identity) return std::unexpected(refused(403, "cernere_login_required", "公開ホストで Cernere にログインした owner か admin だけができる"));
	const auto host = request.header("host").value_or("");
	if (request.header("sec-fetch-site") != std::optional<std::string>("same-origin") || request.header("origin") != std::optional("https://" + host)) return std::unexpected(refused(403, "same_origin_only"));
	return context.web_identity->user_id;
}

Json time(std::int64_t at) { return at == 0 ? Json(nullptr) : Json(shared::format_iso_ms(at)); }
Json word(const std::string& text) { return text.empty() ? Json(nullptr) : Json(text); }

Json app_json(const App& app) {
	return {{"id", app.id}, {"name", app.name}, {"kind", kind_name(app.kind)}, {"owner", app.owner}, {"shared", app.shared}, {"origin", word(app.origin)}, {"redirect", word(app.redirect)}, {"grants", app.grants}, {"state", state_name(app.state)},
		{"keyed", app.keyed}, {"createdAt", time(app.created_at)}, {"decidedBy", word(app.decided_by)}, {"decidedAt", time(app.decided_at)}};
}

std::optional<AppAsk> ask_of(const Json& body) {
	static constexpr std::array<std::string_view, 6> kNames = {"name", "kind", "shared", "origin", "redirect", "grants"};
	for (const auto& [name, value] : body.items()) {
		if (std::ranges::find(kNames, name) == kNames.end()) return std::nullopt;
	}
	const auto text = [&](const char* name) { const auto value = body.value(name, Json("")); return value.is_string() ? value.get<std::string>() : std::string(); };
	AppAsk out{.name = text("name"), .kind = Kind::artifact, .shared = body.value("shared", Json(false)) == Json(true), .origin = text("origin"), .redirect = text("redirect"), .grants = {}};
	const auto kind = text("kind");
	if (kind == "site") out.kind = Kind::site;
	else if (kind == "relay") out.kind = Kind::relay;
	else if (kind != "artifact") return std::nullopt;
	const auto grants = body.find("grants");
	if (grants == body.end() || !grants->is_array()) return std::nullopt;
	for (const auto& grant : *grants) {
		if (!grant.is_string()) return std::nullopt;
		out.grants.push_back(grant.get<std::string>());
	}
	return out;
}

//form で送る画面は referrer を same-origin にする。no-referrer だと、ブラウザは form の送信に発信元を付けず (Origin: null)、signed_in が本人の操作も断る
ServerResponse html(int status, std::string body, const std::string& policy, const char* referrer = "no-referrer") {
	auto out = ServerResponse::text(status, std::move(body), "text/html; charset=utf-8");
	for (const auto& [name, value] : std::initializer_list<std::pair<const char*, std::string>>{{"cache-control", "no-store"}, {"content-security-policy", policy}, {"x-content-type-options", "nosniff"}, {"referrer-policy", referrer}})
		lapilli::http::set_header(out.headers, name, value);
	return out;
}

constexpr const char* kPlainStyle = "style-src 'unsafe-inline'; default-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action ";
std::string plain_page(const std::string& title, const std::string& body) {
	return "<!doctype html>\n<html lang=\"ja\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>" + title +
		"</title><style>:root{color-scheme:light dark;--ground:#f4f5f2;--sheet:#fff;--ink:#1c2326;--soft:#566166;--line:#d3d8d6;--act:#0b5c6b;--on:#fff}"
		"@media(prefers-color-scheme:dark){:root{--ground:#14191b;--sheet:#1d2427;--ink:#e8ecea;--soft:#a3aeb1;--line:#374246;--act:#7cc7d6;--on:#0c2127}}"
		"*{box-sizing:border-box}body{margin:0;background:var(--ground);color:var(--ink);font:16px/1.7 system-ui,\"Hiragino Sans\",\"Noto Sans JP\",\"Yu Gothic UI\",Meiryo,sans-serif;overflow-wrap:anywhere}"
		"main{max-width:34rem;margin:0 auto;padding:40px 16px}h1{font-size:1.4rem;line-height:1.35;margin:0 0 12px}p{margin:8px 0}ul{margin:8px 0;padding-inline-start:1.4em}.soft{color:var(--soft);font-size:.9rem}"
		"form{display:flex;gap:12px;margin-top:24px}button{font:inherit;min-height:44px;padding:6px 20px;border-radius:6px;border:1px solid var(--line);background:var(--sheet);color:var(--ink);cursor:pointer}"
		"button.go{background:var(--act);border-color:var(--act);color:var(--on);font-weight:700}:focus-visible{outline:3px solid var(--act);outline-offset:2px}</style></head><body><main>" + body + "</main></body></html>\n";
}
ServerResponse notice(int status, const std::string& title, const std::string& text) {
	return html(status, plain_page(title, "<h1>" + title + "</h1><p>" + text + "</p><p><a href=\"/fronts\">個人の画面の一覧へ</a></p>"), std::string(kPlainStyle) + "'none'");
}

} // namespace

bool Screens::owns(std::string_view path) { return path == "/fronts" || path == kAuthorize || path == kRoot || (path.starts_with(kRoot) && path[kRoot.size()] == '/'); }

ServerResponse Screens::handle(const ServerRequest& request, const http::RequestContext& context) {
	if (context.public_side && context.web_identity && context.web_identity->organization_role == "cc:screen:fronts") {
        if (!context.client && !context.assistant && request.method == "GET" && request.target == "/fronts")
            return html(200, fronts_page(false, false, false), fronts_policy());
        return http::error_response(403, "screen_only");
    }
    if (request.path == kAuthorize) return authorize(request, context);
	if (context.client || context.assistant) return http::error_response(403, "human_only");
	if (http::is_read(request)) {
		if (auto rejected = http::viewer_rejection(request, context)) return std::move(*rejected);
		if (request.path == "/fronts") return html(200, fronts_page(options_.loops_page, options_.operations_page, options_.joins_page), fronts_policy());
		return request.path == kRoot ? answer_json(200, view(context)) : http::error_response(404, "not_found");
	}
	if (request.method != "POST" || request.path == "/fronts") return http::error_response(405, "method_not_allowed");
	const auto by = signed_in(request, context);
	if (!by) return told(by.error());
	return write(request, *by, http::path_segments(http::path_below(request.path, kRoot).value_or("")));
}

Json Screens::view(const http::RequestContext& context) {
	const auto now = options_.now_ms();
	const auto live = gate_.live();
	std::map<std::string, App> apps;
	Json fronts = Json::array();
	for (auto& app : book_.apps()) {
		fronts.push_back(app_json(app));
		apps.emplace(app.id, std::move(app));
	}
	const auto name_of = [&](const std::string& id) { const auto found = apps.find(id); return found == apps.end() ? Json(nullptr) : Json(found->second.name); };
	Json connections = Json::array();
	for (const auto& connection : book_.connections()) {
		const auto found = apps.find(connection.app);
		if (found == apps.end()) continue;
		const auto& app = found->second;
		connections.push_back({{"id", connection.id}, {"user", connection.user}, {"front", app.id}, {"name", app.name}, {"kind", kind_name(app.kind)}, {"origin", word(app.origin)}, {"page", word(connection.page)}, {"selfDeclared", app.kind == Kind::artifact},
			{"grants", app.grants}, {"connectedAt", time(connection.connected_at)}, {"lastSeenAt", time(connection.last_seen_at)}, {"state", live.contains(connection.id) ? "live" : now - connection.last_seen_at <= kRecentMs ? "recent" : "idle"}});
	}
	Json ended = Json::array();
	for (const auto& row : book_.ended(kEndedShown)) {
		ended.push_back({{"id", row.at("id")}, {"user", row.at("user_id")}, {"name", name_of(row.at("app_id").get<std::string>())}, {"connectedAt", time(row.at("connected_at").get<std::int64_t>())}, {"endedAt", time(row.at("ended_at").get<std::int64_t>())},
			{"reason", row.at("end_reason")}, {"by", row.at("ended_by")}});
	}
	Json people = Json::array();
	for (const auto& row : book_.people()) people.push_back({{"user", row.at("user_id")}, {"passes", row.at("live")}, {"lastUsedAt", time(row.at("last_used_at").get<std::int64_t>())}});
	Json drafts = Json::array();
	for (const auto& draft : book_.drafts(std::nullopt)) {
		drafts.push_back({{"id", draft.id}, {"front", draft.app}, {"name", name_of(draft.app)}, {"user", draft.user}, {"body", draft.body}, {"state", draft.state}, {"problems", draft.problems}, {"createdAt", time(draft.created_at)}, {"decidedBy", word(draft.decided_by)},
			{"decidedAt", time(draft.decided_at)}, {"uid", word(draft.uid)}, {"rev", draft.rev == 0 ? Json(nullptr) : Json(draft.rev)}});
	}
	return {{"contract", kContract}, {"url", options_.front_url}, {"connector", {{"url", options_.front_url + "/mcp"}, {"clientId", kConnectorClient}}}, {"me", context.web_identity ? Json(context.web_identity->user_id) : Json(nullptr)},
		{"grants", front_grants()}, {"fronts", fronts}, {"connections", connections}, {"ended", ended}, {"people", people}, {"drafts", drafts}, {"now", time(now)}};
}

ServerResponse Screens::write(const ServerRequest& request, const std::string& by, const std::vector<std::string>& parts) {
	const auto parsed = request.body.empty() ? std::optional(Json::object()) : lapilli::json::try_parse(request.body);
	if (!parsed || !parsed->is_object()) return http::error_response(400, "invalid_body");
	const auto& body = *parsed;
	const auto done = [&](bool ok) {
		gate_.recheck();
		return ok ? answer_json(200, Json{{"ok", true}}) : http::error_response(404, "not_found_or_done");
	};
	if (parts.empty()) {
		const auto ask = ask_of(body);
		if (!ask) return http::error_response(400, "invalid_body");
		const auto made = book_.register_app(*ask, by);
		return made ? answer_json(200, Json{{"front", app_json(*made)}}) : http::error_response(made.error() == "too_many_fronts" ? 409 : 400, made.error());
	}
	if (parts.size() == 2 && parts[0] == "people" && parts[1] == "revoke") {
		const auto user = body.value("user", Json());
		if (!user.is_string() || user == "") return http::error_response(400, "invalid_body");
		const auto ended = book_.end_person(user.get<std::string>(), by);
		gate_.recheck();
		return answer_json(200, Json{{"ok", true}, {"ended", ended}});
	}
	if (parts.size() == 3 && parts[0] == "connections" && parts[2] == "disconnect") return done(book_.disconnect(parts[1], "disconnected", by));
	if (parts.size() == 3 && parts[0] == "drafts" && parts[2] == "decline") return done(book_.close_draft(parts[1], "declined", by));
	if (parts.size() == 3 && parts[0] == "drafts" && parts[2] == "adopt") return adopt(parts[1], by);
	if (parts.size() == 2 && parts[1] == "approve") return done(book_.approve(parts[0], by));
	if (parts.size() == 2 && parts[1] == "stop") return done(book_.stop(parts[0], by));
	if (parts.size() == 2 && parts[1] == "key") {
		const auto key = book_.new_key(parts[0], by);
		gate_.recheck();
		return key ? answer_json(200, Json{{"key", *key}}) : http::error_response(404, "not_found_or_done");
	}
	return http::error_response(404, "not_found");
}

ServerResponse Screens::adopt(const std::string& id, const std::string& by) {
	const std::lock_guard lock(adopting_);
	const auto draft = book_.draft(id);
	if (!draft || draft->state != "open") return http::error_response(404, "not_found_or_done");
	if (!workflows_.save || !workflows_.check) return told(refused(503, "workflows_not_open", "この Cc では、ワークフローの登録を開いていない"));
	//出した後に、つないでいる物が変わっているかもしれない。保存の役割は、採用する人の物で見る
	const auto checked = workflows_.check(by, draft->body);
	if (checked.status != 200) return told(checked);
	if (checked.body.value("startable", Json(false)) != Json(true)) {
		auto out = refused(409, "has_problems", "直す所がある。個人の画面で直して、出し直す");
		out.body["problems"] = checked.body.value("problems", Json::array());
		return told(out);
	}
	const auto saved = workflows_.save(by, draft->body);
	if (saved.status != 200) return told(saved);
	const auto uid = saved.body.at("workflow").at("uid").get<std::string>();
	(void)book_.close_draft(id, "adopted", by, uid, saved.body.at("version").at("rev").get<std::int64_t>());
	return answer_json(200, Json{{"ok", true}, {"uid", uid}, {"rev", saved.body.at("version").at("rev")}});
}

ServerResponse Screens::authorize(const ServerRequest& request, const http::RequestContext& context) {
	const bool answers = request.method == "POST";
	if (!answers && !http::is_read(request)) return http::error_response(405, "method_not_allowed");
	if (context.client || context.assistant) return http::error_response(403, "human_only");
	if (!context.public_side || !context.web_identity) return notice(403, "ログインが要ります", "公開ホストで Cernere にログインした owner か admin だけが、個人の画面をつなげます。");
	if (answers) {
		if (const auto by = signed_in(request, context); !by) return notice(403, "受け付けられません", "この画面から押し直してください。");
	}
	const auto form = lapilli::url::parse_query(answers ? request.body : request.query);
	const auto get = [&](const char* name) { const auto all = lapilli::url::query_get_all(form, name); return all.size() == 1 ? all[0] : std::string(); };
	const auto client = get("client_id");
	const auto redirect = get("redirect_uri");
	const auto& user = context.web_identity->user_id;
	//戻り先が登録と合うまでは、どこへも送り返さない
	const bool connector = client == kConnectorClient;
	const auto app = connector ? std::nullopt : book_.app(client);
	if (connector ? redirect != kConnectorCallback : (!app || !app->usable_by(user) || app->redirect.empty() || app->redirect != redirect)) return notice(400, "つなげません", "画面の登録か、戻り先が合いません。登録した ID と戻り先を確かめてください。");
	if (app && app->state != AppState::approved) return notice(403, "まだつなげません", app->state == AppState::waiting ? "管理者の承認を待っています。" : "管理者が止めた画面です。");
	const auto state = get("state");
	const auto challenge = get("code_challenge");
	const auto resource = get("resource");
	const auto back = [&](const std::string& query) {
		ServerResponse out;
		out.status = 303;
		out.headers = {{"location", redirect + "?" + query + (state.empty() ? "" : "&state=" + lapilli::url::encode_uri_component(state)) + "&iss=" + lapilli::url::encode_uri_component(options_.front_url)}, {"cache-control", "no-store"}, {"referrer-policy", "no-referrer"}};
		return out;
	};
	if (state.size() > kMaxState) return notice(400, "つなげません", "画面が送ってきた値が長すぎます。");
	if (get("response_type") != "code" || get("code_challenge_method") != "S256" || challenge.size() != 43) return back("error=invalid_request");
	if (!resource.empty() && resource != options_.front_url + "/mcp" && resource != options_.front_url && resource != options_.front_url + "/") return back("error=invalid_target");
	if (answers) {
		if (get("answer") != "allow") return back("error=access_denied");
		return back("code=" + lapilli::url::encode_uri_component(book_.new_code({.user = user, .client = client, .redirect = redirect, .challenge = challenge})));
	}
	std::string body = "<h1>" + (connector ? std::string("Claude のコネクタ") : "「" + escaped(app->name) + "」") + "に、Cc のあなたの範囲を使わせますか</h1>";
	if (connector) {
		body += "<p>あなたが登録して承認された Artifact の画面が、あなたとして Cc を読み書きできるようになります。</p><p class=\"soft\">Claude との会話からも、同じ道具を呼べます。画面の許可に無い物と、承認などの人の操作はできません。</p>";
	} else {
		body += "<p>戻り先は <b>" + escaped(app->origin) + "</b> です。使えるのは次の範囲だけです。</p><ul>";
		for (const auto& grant : app->grants) body += "<li>" + escaped(grant) + "</li>";
		body += "</ul>";
	}
	body += "<p class=\"soft\">ログイン中: " + escaped(user) + "。後から「個人の画面」でいつでも切れます。</p><form method=\"post\" action=\"/fronts/authorize\">";
	for (const char* name : {"client_id", "redirect_uri", "response_type", "code_challenge", "code_challenge_method", "state", "resource"}) {
		if (const auto value = get(name); !value.empty()) body += std::string("<input type=\"hidden\" name=\"") + name + "\" value=\"" + escaped(value) + "\">";
	}
	body += "<button class=\"go\" name=\"answer\" value=\"allow\">使わせる</button><button name=\"answer\" value=\"deny\">やめる</button></form>";
	const auto target = lapilli::url::parse(redirect);
	return html(200, plain_page("個人の画面をつなぐ", body), std::string(kPlainStyle) + "'self' " + (target ? target->origin() : std::string()), "same-origin");
}

} // namespace concordia::custom_frontend
