// Domain: http-interface
#include "http/login_door.hpp"

#include "knowledge_search/answer.hpp"
#include "web_sso/login_ticket.hpp"

#include <lapilli/url.hpp>

#include <format>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
namespace sso = web_sso;

namespace {

constexpr int kPerCaller = 30;
constexpr int kInTotal = 300;
constexpr std::size_t kMaxCallers = 1000;
constexpr std::int64_t kWindowSeconds = 60;
constexpr std::size_t kMaxCode = 128;

sso::HeaderReader reader_of(const ServerRequest& request) {
	return [&request](std::string_view name) { return request.header(name); };
}

void guard(ServerResponse& response) {
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	lapilli::http::set_header(response.headers, "referrer-policy", "no-referrer");
	lapilli::http::set_header(response.headers, "x-content-type-options", "nosniff");
}

ServerResponse go(const std::string& location) {
	auto response = ServerResponse::text(303, "");
	lapilli::http::set_header(response.headers, "location", location);
	guard(response);
	return response;
}

//ログインの途中で止まったときの画面。again は、やり直すときに開く場所
ServerResponse page(int status, const std::string& title, const std::string& text, const std::string& again) {
	auto response = ServerResponse::text(status, std::format(R"(<!doctype html>
<html lang="ja"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>{0} - Concordia</title>
<style>:root{{color-scheme:light dark}}body{{font:1rem/1.7 system-ui,sans-serif;max-width:34rem;margin:15vh auto;padding:0 1.25rem}}h1{{font-size:1.3rem}}</style></head>
<body><h1>{0}</h1><p>{1}</p><p><a href="{2}">もう一度ログインする</a></p></body></html>)",
		knowledge_search::escape_html(title), knowledge_search::escape_html(text), knowledge_search::escape_html(again)), "text/html; charset=utf-8");
	guard(response);
	lapilli::http::set_header(response.headers, "content-security-policy", "default-src 'none'; style-src 'unsafe-inline'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
	return response;
}

bool is_login_path(const ServerRequest& request) { return request.path == sso::kLoginPath || request.path == sso::kCallbackPath; }

} // namespace

ServerResponse send_to_login(const ServerRequest& request, const std::string& public_host, const std::string& reason) {
	const auto header = reader_of(request);
	if (sso::host_without_port(request.header("host")) == public_host && sso::is_page_visit(request.method, header)) return go(sso::login_location(request.target));
	auto response = ServerResponse::text(401, reason);
	guard(response);
	return response;
}

LoginDoor::LoginDoor(sso::CernereLink& link, Options options) : link_(link), options_(std::move(options)), lane_(2, 32) {
	if (!options_.log) options_.log = [](const std::string&) {};
}

lapilli::http::Handler LoginDoor::wrap(lapilli::http::Handler next) {
	auto closed = [this, next = std::move(next)](ServerRequest&& request, lapilli::http::Responder responder) {
		if (link_.linked() || !sso::is_public_request(link_.place().public_host, reader_of(request))) {
			next(std::move(request), std::move(responder));
			return;
		}
		responder.send(send_to_login(request, link_.place().public_host, "Cernere につながるまで、外からは開けません"));
	};
	return divert([this](const ServerRequest& request) { return handle(request); },
		[this](const ServerRequest& request) {
			return is_login_path(request) && !request.upgrade && sso::host_without_port(request.header("host")) == link_.place().public_host;
		},
		lane_, std::move(closed));
}

bool LoginDoor::too_many(const ServerRequest& request) {
	const auto caller = request.header("cf-connecting-ip").value_or(request.remote_address);
	const auto now = options_.now();
	const std::lock_guard lock(mutex_);
	if (now - window_ >= kWindowSeconds || now < window_) {
		counts_.clear();
		total_ = 0;
		window_ = now;
	}
	//名前が増えすぎたら、知らない相手は 1 つにまとめて数える
	const auto known = counts_.contains(caller) || counts_.size() < kMaxCallers;
	if (++counts_[known ? caller : std::string()] > kPerCaller) return true;
	//断った分は全体に数えない。1 人が押し続けても、ほかの人は入れる
	return ++total_ > kInTotal;
}

ServerResponse LoginDoor::handle(const ServerRequest& request) {
	if (request.method != "GET") {
		auto response = ServerResponse::text(405, "Method not allowed");
		lapilli::http::set_header(response.headers, "allow", "GET");
		guard(response);
		return response;
	}
	if (too_many(request)) {
		auto response = page(429, "少し待ってください", "ログインの回数が多すぎます。1 分ほど待ってから、もう一度お試しください。", std::string(sso::kLoginPath));
		lapilli::http::set_header(response.headers, "retry-after", std::to_string(kWindowSeconds));
		return response;
	}
	return request.path == sso::kLoginPath ? begin(request) : finish(request);
}

ServerResponse LoginDoor::begin(const ServerRequest& request) {
	const auto query = lapilli::url::parse_query(request.query);
	const auto ticket = sso::new_ticket(lapilli::url::query_get(query, "to").value_or("/"), options_.now());
	const auto again = sso::login_location(ticket.to);
	if (!sso::read_cookie(sso::kEnteredCookie, request.header("cookie")).empty() && !lapilli::url::query_get(query, "again")) {
		return page(409, "ログインのすぐあとに、またログインへ戻りました", "回り続けないように、ここで止めています。もう一度ログインしても同じなら、Cernere であなたがまだ管理者かと、この Concordia の登録を確かめてください。",
			again + (again.contains('?') ? "&again=1" : "?again=1"));
	}
	try {
		auto response = go(link_.login_url(ticket.state, sso::code_challenge(ticket)));
		response.headers.emplace_back("set-cookie", sso::ticket_cookie(ticket, link_.box()));
		return response;
	} catch (const sso::CernereLinkUnsupported&) {
		return page(503, "Cernere が自動接続に対応していません", "つなぐ先の Cernere が前の版か、自動接続を止めています。Cernere を新しくしてから、もう一度開いてください。", again);
	} catch (const std::exception& error) {
		options_.log(std::string("login could not start: ") + error.what());
		return page(503, "Cernere につながりません", "ログインの相手の Cernere が答えません。少し待ってから、もう一度お試しください。", again);
	}
}

ServerResponse LoginDoor::finish(const ServerRequest& request) {
	const auto query = lapilli::url::parse_query(request.query);
	const auto value = [&query](const char* name) { return lapilli::url::query_get(query, name).value_or(""); };
	const auto ticket = sso::read_ticket(request.header("cookie"), value("state"), link_.box(), options_.now());
	const auto stop = [](ServerResponse response) {
		response.headers.emplace_back("set-cookie", sso::clear_ticket_cookie());
		return response;
	};
	//始めた控えの無いブラウザでは、番号を Cernere へ出さない
	if (!ticket) return page(400, "ログインをやり直してください", "このブラウザで始めたログインではないか、時間がたちすぎています。", std::string(sso::kLoginPath));
	const auto again = sso::login_location(ticket->to);
	const auto code = value("code");
	if (!value("error").empty() || code.empty() || code.size() > kMaxCode) return stop(page(403, "ログインをやめました", "Cernere で「やめる」を選んだため、つないでいません。", again));
	try {
		const auto entered = link_.finish(code, ticket->verifier, value("first") == "1");
		auto response = stop(go(ticket->to));
		response.headers.emplace_back("set-cookie", sso::sso_cookie(entered.enterprise_token, entered.session.expires_at - static_cast<double>(options_.now())));
		response.headers.emplace_back("set-cookie", sso::entered_cookie());
		return response;
	} catch (const sso::CernereRejected& error) {
		options_.log(std::string("login refused: ") + error.what());
		//資格情報が古くなっていれば、次のログインがつなぎ直しになる
		return stop(page(403, "ログインできませんでした", "Cernere がこのログインを認めませんでした。もう一度ログインすると、つなぎ直しが要るかどうかも Cernere が確かめます。", again));
	} catch (const sso::CernereUnavailable& error) {
		options_.log(std::string("login could not finish: ") + error.what());
		return stop(page(503, "Cernere につながりません", "ログインの途中で Cernere が答えなくなりました。少し待ってから、もう一度お試しください。", again));
	} catch (const std::exception& error) {
		options_.log(std::string("login failed: ") + error.what());
		return stop(page(500, "ログインを終えられませんでした", "Concordia の中で失敗しました。もう一度お試しください。", again));
	}
}

} // namespace concordia::http
