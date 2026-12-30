// Domain: http-interface
#include "http/ws_server.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <ctime>
#include <utility>

namespace concordia::http {
namespace {
//metadata が持つ enrollment (concordia_spawn_id)。TS 版 recordedSpawnId と同じ読み方:
//秘密を持たなければ空、壊れていれば nullopt (手動セッションとみなすと認証迂回になる)
std::optional<std::string> recorded_spawn_id(const std::optional<std::string>& metadata) {
	if (!metadata || metadata->empty()) return std::string();
	const auto parsed = lapilli::json::try_parse(*metadata);
	if (!parsed || !parsed->is_object()) return std::nullopt;
	const auto it = parsed->find("concordia_spawn_id");
	if (it == parsed->end()) return std::string();
	if (!it->is_string()) return std::nullopt;
	const std::string value = lapilli::text::js_trim(it->get<std::string>());
	if (value.empty()) return std::nullopt;
	return value;
}

bool secrets_match(std::string_view expected, std::string_view supplied) {
	std::size_t diff = expected.size() ^ supplied.size();
	const std::size_t n = std::max(expected.size(), supplied.size());
	for (std::size_t i = 0; i < n; ++i) {
		const char a = i < expected.size() ? expected[i] : '\0';
		const char b = i < supplied.size() ? supplied[i] : '\0';
		diff |= static_cast<unsigned char>(a ^ b);
	}
	return diff == 0;
}


struct Presence {
	lapilli::http::WebSocket socket;
	bool counted = false;
	bool registered = false;
	std::int64_t last = 0;
};
} // namespace

lapilli::http::Handler with_session_ws(lapilli::http::Handler next, WsServerDeps deps, std::shared_ptr<std::atomic_size_t> count) {
	if (!deps.now_sec) deps.now_sec = [] { return static_cast<std::int64_t>(std::time(nullptr)); };
	return [next = std::move(next), deps = std::move(deps), count](lapilli::http::ServerRequest&& req, lapilli::http::Responder reply) {
		if (req.path != "/ws") return next(std::move(req), std::move(reply));
		if (!req.upgrade || !deps.sessions || !deps.authorize_upgrade || !deps.authorize_upgrade(req)) {
			reply.send(lapilli::http::ServerResponse::json(403, "{}"));
			return;
		}
		const auto id = req.query.empty() ? std::string{} : req.query.substr(std::min<std::size_t>(8, req.query.size()));
		int credentials = 0;
		for (const auto& h : req.headers) if (lapilli::text::ascii_lower(h.first) == "x-concordia-enrollment") ++credentials;
		if ((!req.query.empty() && (!req.query.starts_with("session=") || id.empty())) ||
			id.size() > 128 || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:-") != std::string::npos ||
			credentials > 1 || (id.empty() && credentials)) {
			reply.send(lapilli::http::ServerResponse::json(400, "{}"));
			return;
		}
		auto* repo = deps.sessions;
		auto now = deps.now_sec;
		auto peer = std::make_shared<Presence>();
		auto supplied = req.header("x-concordia-enrollment").value_or("");
		lapilli::http::WebSocketEvents events;
		events.on_open = [peer, repo, id, now, count, supplied = std::move(supplied)]() mutable {
			++*count;
			peer->counted = true;
			peer->last = now();
			if (!id.empty()) {
				const auto row = repo->find(id);
				if (!row) return peer->socket.close(1008, "unknown session id");
				const auto expected = recorded_spawn_id(row->metadata);
				const bool ok = expected && secrets_match(*expected, supplied);
				supplied.clear();
				if (!ok) return peer->socket.close(1008, "invalid session enrollment");
				if (!repo->ws_connected(id, peer->last)) return peer->socket.close(1008, "unknown session id");
				peer->registered = true;
			}
			lapilli::Json hello{{"v", 1}, {"type", "hello"}, {"service", "concordia"}, {"ts", peer->last}, {"session_id", nullptr}};
			if (!id.empty()) hello["session_id"] = id;
			if (!peer->socket.send(lapilli::json::stringify(hello))) peer->socket.abort();
		};
		events.on_message = [peer, repo, id, now](std::string&&) {
			const auto at = now();
			if (peer->registered && at - peer->last >= 10) {
				repo->touch(id, at);
				peer->last = at;
			}
		};
		events.on_close = [peer, repo, id, now, count] {
			if (peer->counted) --*count;
			if (peer->registered) repo->ws_disconnected(id, now());
		};
		lapilli::http::WebSocketOptions options;
		options.limits.max_message_bytes = 65536;
		options.limits.idle_timeout = std::chrono::seconds(60);
		peer->socket = reply.upgrade(options, std::move(events));
	};
}
} // namespace concordia::http
