// Domain: http-interface
#include "http/line_webhook_routes.hpp"

#include "federation/transport_policy.hpp"
#include "http/staff_routes.hpp"
#include "http/zod_check.hpp"
#include "line_webhook/hub.hpp"
#include "shared/number_text.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
namespace lw = concordia::line_webhook;

namespace {

constexpr std::string_view kRoot = "/v1/admin/line-webhook";
//チャネルアクセストークン (長期) でも収まる長さ。超える値は貼り間違いとして弾く
constexpr std::size_t kMaxSecretLength = 4096;
//一覧に出すトーク ID の先頭の文字数
constexpr std::size_t kTalkIdPrefixLength = 5;
constexpr std::size_t kBodyLimit = 64 * 1024;

ServerResponse json(int status, const Json& body) {
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

ServerResponse error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return json(status, body);
}

ServerResponse error_detail(int status, const char* code, const std::string& detail) {
	Json body = Json::object();
	body["error"] = code;
	body["detail"] = detail;
	return json(status, body);
}

ServerResponse invalid_secret_value() {
	return error_detail(400, "invalid_value", "1〜" + std::to_string(kMaxSecretLength) + " 文字で入力します");
}

//path を "/" で分けて、各部分の percent を戻す (Hono の c.req.param と同じ。戻せなければそのまま)
std::vector<std::string> segments(std::string_view rest) {
	std::vector<std::string> out;
	std::size_t start = 0;
	while (start <= rest.size()) {
		const auto slash = rest.find('/', start);
		const auto piece = rest.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
		const auto decoded = lapilli::url::decode_uri_component(piece);
		out.push_back(decoded ? *decoded : std::string(piece));
		if (slash == std::string_view::npos) break;
		start = slash + 1;
	}
	return out;
}

//{ "value": "..." } の value (前後の空白を落とす)。空・長すぎ・形違いは nullopt
std::optional<std::string> read_secret_value(const ServerRequest& request) {
	const Json body = zod::read_body(request, kBodyLimit);
	if (!body.is_object()) return std::nullopt;
	const auto it = body.find("value");
	if (it == body.end() || !it->is_string()) return std::nullopt;
	auto value = lapilli::text::js_trim(it->get<std::string>());
	if (value.empty() || lapilli::text::js_length(value) > kMaxSecretLength) return std::nullopt;
	return value;
}

Json channel_status(lw::SettingsStore& store, const std::string& channel) {
	const auto secrets = lw::read_channel_secrets(store, channel);
	Json out = Json::object();
	out["channel_secret_set"] = secrets.channel_secret.has_value();
	out["channel_access_token_set"] = secrets.channel_access_token.has_value();
	return out;
}

Json ok_with(const Json& extra) {
	Json out = Json::object();
	out["ok"] = true;
	for (const auto& [key, value] : extra.items()) out[key] = value;
	return out;
}

std::optional<lw::Target> find_service(const std::vector<lw::Target>& targets, const std::string& name) {
	for (const auto& target : targets) {
		if (target.name == name) return target;
	}
	return std::nullopt;
}

Json describe_service(lw::SettingsStore& store, const lw::Target& target) {
	Json out = Json::object();
	out["name"] = target.name;
	out["channel"] = target.channel;
	out["enabled"] = target.enabled;
	out["keywords"] = target.keywords;
	out["relay_token_set"] = lw::read_relay_token(store, target.name).has_value();
	out["push_token_set"] = lw::read_push_token_hash(store, target.name).has_value();
	out["push_enabled"] = lw::read_push_enabled(store, target.name);
	return out;
}

//LINE の ID は先頭 1 文字で種類が分かる (C: グループ、R: トークルーム、U: ユーザー)
const char* talk_kind(const std::string& talk_id) {
	if (talk_id.empty()) return "unknown";
	switch (talk_id[0]) {
	case 'C': return "group";
	case 'R': return "room";
	case 'U': return "user";
	default: return "unknown";
	}
}

//トーク ID は先頭数文字だけ (全体は LINE のユーザー / グループを特定できるので出さない)
Json describe_link(const lw::TalkLinkRow& row) {
	Json out = Json::object();
	out["id"] = row.id;
	out["channel"] = row.channel;
	out["talk_kind"] = talk_kind(row.talk_id);
	out["talk_id_prefix"] = lapilli::text::js_slice(row.talk_id, 0, static_cast<long long>(kTalkIdPrefixLength));
	out["service"] = row.service;
	out["is_default"] = row.is_default;
	out["linked_at"] = row.linked_at;
	return out;
}

//紐付けの id (数字だけ。TS 版の Number(...) より狭い)
std::optional<std::int64_t> parse_link_id(const std::string& raw) {
	if (raw.empty() || raw.size() > 15) return std::nullopt;
	if (!std::all_of(raw.begin(), raw.end(), [](char c) { return c >= '0' && c <= '9'; })) return std::nullopt;
	return shared::require_integer<long long>(raw);
}

ServerResponse channels_route(const LineWebhookAdminDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	const auto targets = deps.targets();
	//GET /channels
	if (parts.size() == 1) {
		if (request.method != "GET" && request.method != "HEAD") return error(404, "not_found");
		Json channels = Json::array();
		for (const auto& name : lw::list_channels(targets)) {
			Json channel = Json::object();
			channel["name"] = name;
			channel["webhook_path"] = std::string(lw::kHookPathPrefix) + "/" + name;
			Json services = Json::array();
			for (const auto& target : targets) {
				if (target.channel == name) services.push_back(target.name);
			}
			channel["services"] = std::move(services);
			const auto status = channel_status(*deps.settings, name);
			for (const auto& [key, value] : status.items()) channel[key] = value;
			channels.push_back(std::move(channel));
		}
		Json body = Json::object();
		body["channels"] = std::move(channels);
		return json(200, body);
	}
	//PUT|DELETE /channels/:channel/secrets/:field
	if (parts.size() != 4 || parts[2] != "secrets" || (request.method != "PUT" && request.method != "DELETE")) {
		return error(404, "not_found");
	}
	const auto& channel = parts[1];
	const auto& field = parts[3];
	const auto names = lw::list_channels(targets);
	if (std::find(names.begin(), names.end(), channel) == names.end()) return error(404, "unknown_channel");
	if (!lw::is_channel_secret_field(field)) return error(404, "unknown_field");
	const auto key = lw::channel_secret_key(channel, field);
	if (request.method == "PUT") {
		const auto value = read_secret_value(request);
		if (!value) return invalid_secret_value();
		deps.settings->set(key, *value);
	} else {
		deps.settings->remove(key);
	}
	return json(200, ok_with(channel_status(*deps.settings, channel)));
}

ServerResponse services_route(const LineWebhookAdminDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	const auto targets = deps.targets();
	//GET /services
	if (parts.size() == 1) {
		if (request.method != "GET" && request.method != "HEAD") return error(404, "not_found");
		Json services = Json::array();
		for (const auto& target : targets) services.push_back(describe_service(*deps.settings, target));
		Json body = Json::object();
		body["services"] = std::move(services);
		return json(200, body);
	}
	if (parts.size() != 3) return error(404, "not_found");
	const auto& action = parts[2];
	const auto& method = request.method;
	const bool known = (action == "relay-token" && (method == "PUT" || method == "DELETE"))
		|| (action == "push-token" && (method == "POST" || method == "DELETE"))
		|| (action == "push-enabled" && method == "PUT")
		|| (action == "keywords" && method == "PUT");
	if (!known) return error(404, "not_found");
	const auto target = find_service(targets, parts[1]);
	if (!target) return error(404, "unknown_service");
	auto& store = *deps.settings;
	if (action == "relay-token") {
		const auto key = lw::service_key(target->name, "relay_token");
		Json out = Json::object();
		if (method == "PUT") {
			const auto value = read_secret_value(request);
			if (!value) return invalid_secret_value();
			store.set(key, *value);
			out["relay_token_set"] = true;
		} else {
			store.remove(key);
			out["relay_token_set"] = false;
		}
		return json(200, ok_with(out));
	}
	if (action == "push-token") {
		Json out = Json::object();
		if (method == "POST") {
			//平文はこの応答で一度だけ返し、Cc はハッシュだけを持つ
			out["push_token"] = lw::issue_push_token(store, target->name);
			out["push_token_set"] = true;
			auto response = json(200, ok_with(out));
			lapilli::http::set_header(response.headers, "cache-control", "no-store");
			return response;
		}
		store.remove(lw::service_key(target->name, "push_token_sha256"));
		out["push_token_set"] = false;
		return json(200, ok_with(out));
	}
	if (action == "push-enabled") {
		const Json body = zod::read_body(request, kBodyLimit);
		const auto it = body.is_object() ? body.find("enabled") : body.end();
		if (!body.is_object() || it == body.end() || !it->is_boolean()) {
			return error_detail(400, "invalid_value", "enabled は true / false で送ります");
		}
		const bool enabled = it->get<bool>();
		lw::write_push_enabled(store, target->name, enabled);
		Json out = Json::object();
		out["push_enabled"] = enabled;
		return json(200, ok_with(out));
	}
	//keywords
	const Json body = zod::read_body(request, kBodyLimit);
	Json raw_keywords;	//undefined と同じ扱い (null)
	if (body.is_object()) {
		const auto it = body.find("keywords");
		if (it != body.end()) raw_keywords = *it;
	}
	auto normalized = lw::normalize_keywords(raw_keywords);
	if (const auto* detail = std::get_if<std::string>(&normalized)) return error_detail(400, "invalid_keywords", *detail);
	const auto keywords = std::get<std::vector<std::string>>(std::move(normalized));
	const auto entries = lw::replace_target_keywords(deps.read_targets_setting(), target->name, keywords);
	//設定が読めない (手で壊された等) なら書き換えない
	if (!entries || lw::validate_entries(*entries).has_value()) return error(409, "targets_setting_unreadable");
	deps.write_targets_setting(*entries);
	Json out = Json::object();
	out["keywords"] = keywords;
	return json(200, ok_with(out));
}

ServerResponse links_route(const LineWebhookAdminDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	//GET /links
	if (parts.size() == 1) {
		if (request.method != "GET" && request.method != "HEAD") return error(404, "not_found");
		Json links = Json::array();
		for (const auto& row : deps.talk_links->list()) links.push_back(describe_link(row));
		Json body = Json::object();
		body["links"] = std::move(links);
		return json(200, body);
	}
	const bool set_default = parts.size() == 3 && parts[2] == "default" && request.method == "PUT";
	const bool remove = parts.size() == 2 && request.method == "DELETE";
	if (!set_default && !remove) return error(404, "not_found");
	const auto id = parse_link_id(parts[1]);
	const bool done = id && (set_default ? deps.talk_links->set_default(*id) : deps.talk_links->remove(*id));
	if (!done) return error(404, "unknown_link");
	Json out = Json::object();
	out["ok"] = true;
	return json(200, out);
}

} // namespace

std::optional<ServerResponse> handle_line_webhook_admin(const LineWebhookAdminDeps& deps, const ServerRequest& request,
	const RequestContext& context) {
	const std::string_view path = request.path;
	if (path != kRoot && path.rfind(std::string(kRoot) + "/", 0) != 0) return std::nullopt;
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (read) {
		const bool local = federation::is_loopback_address(request.remote_address) && !context.public_side;
		if (!context.viewer.is_admin && !local) return error(403, "loopback_only");
	} else if (auto rejected = admin_actor_rejection(context.admin_actor)) {
		return std::move(*rejected);
	}
	if (!deps.settings || !deps.talk_links || !deps.targets) return error(503, "line_webhook_unavailable");
	if (path.size() <= kRoot.size() + 1) return error(404, "not_found");
	const auto parts = segments(path.substr(kRoot.size() + 1));
	if (parts.empty()) return error(404, "not_found");
	try {
		if (parts[0] == "channels") return channels_route(deps, request, parts);
		if (parts[0] == "services") return services_route(deps, request, parts);
		if (parts[0] == "links") return links_route(deps, request, parts);
	} catch (const std::exception&) {
		//DB の文言などは返さない
		return error(500, "internal_error");
	}
	return error(404, "not_found");
}

} // namespace concordia::http
