// Domain: taskflow
#include "actio/chat_proxy.hpp"

#include "org/registry.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>

namespace concordia::actio {

namespace {

constexpr std::int64_t kScopeTtlMs = 10 * 60 * 1000;
constexpr std::int64_t kDeadlineMs = 25000;
constexpr const char* kDiscordApi = "https://discord.com/api/v10";
constexpr const char* kSlackApi = "https://slack.com/api/";
constexpr std::array<std::string_view, 9> kSlackMethods = {"auth.test", "conversations.info", "conversations.history", "conversations.replies", "conversations.list",
	"conversations.create", "conversations.setTopic", "conversations.archive", "chat.postMessage"};

bool is_discord_id(std::string_view text) {
	return text.size() >= 5 && text.size() <= 25 && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

ChatAnswer refused(int status, const char* error) { return {status, lapilli::json::stringify(Json{{"error", error}}), std::nullopt}; }

//EXCUBITOR_SERVICE_CONFIG_JSON の 1 つの鍵。注入が無い・鍵が無いなら nullopt。形が違えば投げる
std::optional<Json> service_config(const ChatEnv& env, const char* key) {
	const auto raw = env("EXCUBITOR_SERVICE_CONFIG_JSON");
	if (!raw || lapilli::text::js_trim(*raw).empty()) return std::nullopt;
	const auto config = lapilli::json::parse(*raw);
	if (!config.is_object()) throw std::runtime_error("not an object");
	const auto it = config.find(key);
	return it == config.end() ? std::nullopt : std::optional(*it);
}

ChatDestination destination(const Json& row) {
	static const std::set<std::string> kKeys = {"teamId", "subsidiaryId", "workspaceId", "credentialSource"};
	const auto text = [&](const char* key) {
		const auto value = row.at(key).get<std::string>();
		const auto length = lapilli::text::js_length(value);
		if (length < 1 || length > 200) throw std::runtime_error("bad length");
		return value;
	};
	for (const auto& [key, value] : row.items()) {
		if (!kKeys.contains(key)) throw std::runtime_error("unknown key");
	}
	ChatDestination out{text("teamId"), text("subsidiaryId"), text("workspaceId"), false};
	if (!is_discord_id(out.workspace_id)) throw std::runtime_error("bad workspace");
	if (row.contains("credentialSource")) {
		const auto source = row.at("credentialSource").get<std::string>();
		if (source != "headquarters" && source != "subsidiary") throw std::runtime_error("bad source");
		out.headquarters_credential = source == "headquarters";
	}
	return out;
}

bool is_allowed_discord(const ChatRequest& request) {
	if (!is_discord_id(request.workspace_id) || request.path.find_first_of("\\#") != std::string::npos) return false;
	const auto path = request.path.substr(0, request.path.find('?'));
	if (path.find('%') != std::string::npos) return false;
	const auto guild = "/guilds/" + request.workspace_id;
	const bool get = request.method == "GET";
	const bool post = request.method == "POST";
	if (get && (path == "/users/@me" || path == guild + "/threads/active")) return true;
	if ((get || post) && path == guild + "/channels") return true;
	if (!path.starts_with("/channels/")) return false;
	const auto parts = lapilli::text::split(path.substr(1), '/');	//channels, <id>, …
	if (!is_discord_id(parts[1])) return false;
	if (parts.size() == 2) return get || request.method == "PATCH";
	if (parts[2] == "messages") {
		if (parts.size() == 3) return get || post;
		if (!is_discord_id(parts[3])) return false;
		return parts.size() == 4 ? get : post && parts.size() == 5 && parts[4] == "threads";
	}
	return get && parts.size() == 5 && parts[2] == "threads" && parts[3] == "archived" && parts[4] == "public";
}

} // namespace

std::string read_chat_secret(const ChatEnv& env) {
	if (const auto secret = env("ACTIO_CHAT_SHARED_SECRET")) return *secret;
	try {
		const auto value = service_config(env, "actioChatSharedSecret");
		return value ? value->get<std::string>() : std::string();
	} catch (const std::exception&) {
		throw std::runtime_error("Invalid Actio chat runtime configuration");
	}
}

std::vector<ChatDestination> read_chat_destinations(const ChatEnv& env) {
	try {
		const auto raw = env("CONCORDIA_ACTIO_CHAT_DESTINATIONS");
		auto rows = raw ? lapilli::json::parse(*raw) : service_config(env, "actioChatDestinations").value_or(Json::array());
		if (!raw && rows.is_null()) rows = Json::array();
		if (!rows.is_array() || rows.size() > 200) throw std::runtime_error("not a list");
		std::vector<ChatDestination> out;
		std::set<std::string> seen;
		for (const auto& row : rows) {
			out.push_back(destination(row));
			if (!seen.insert(out.back().team_id).second) throw std::runtime_error("duplicate team");
		}
		return out;
	} catch (const std::exception&) {
		throw std::runtime_error("Invalid Actio chat destination configuration");
	}
}

bool is_allowed_chat_request(const ChatRequest& request) {
	if (request.platform != "slack") return is_allowed_discord(request);
	return request.method == "POST" && std::find(kSlackMethods.begin(), kSlackMethods.end(), request.path) != kSlackMethods.end();
}

std::optional<ChatCredentials> chat_credentials(org::Store& store, const std::vector<ChatDestination>& destinations, const HeadquartersChat& headquarters,
	const std::function<std::optional<std::string>(const std::string&)>& decrypt, const ChatRequest& request) {
	const auto team = org::find_team(store, request.team_id, false);
	if (!team) return std::nullopt;
	const auto own_token = [&](const Json& company) -> std::optional<std::string> {
		const auto encrypted = org::text_of(company, "bot_token_enc");
		return encrypted && !encrypted->empty() ? decrypt(*encrypted) : std::nullopt;
	};
	const auto binding = std::find_if(destinations.begin(), destinations.end(), [&](const ChatDestination& d) { return d.team_id == request.team_id; });
	if (binding != destinations.end()) {
		const auto company = org::find_subsidiary(store, binding->subsidiary_id);
		if (!company || company->at("enabled") != 1 || company->at("mode") != "subsidiary" || company->at("platform") != "discord" || request.platform != "discord" ||
			request.workspace_id != binding->workspace_id || org::text_of(*company, "guild_id") != binding->workspace_id) {
			return std::nullopt;
		}
		const auto token = !binding->headquarters_credential ? own_token(*company) : headquarters.discord_enabled ? headquarters.discord_token : std::nullopt;
		return token ? std::optional(ChatCredentials{*token, binding->workspace_id}) : std::nullopt;
	}
	if (const auto subsidiary_id = org::text_of(*team, "subsidiary_id")) {
		const auto company = org::find_subsidiary(store, *subsidiary_id);
		if (!company || company->at("enabled") != 1 || company->at("platform") != request.platform) return std::nullopt;
		if (company->at("mode") != "desk") {
			const auto token = own_token(*company);
			return token ? std::optional(ChatCredentials{*token, org::text_of(*company, "guild_id")}) : std::nullopt;
		}
	}
	const auto& token = request.platform == "slack" ? headquarters.slack_token : headquarters.discord_token;
	if (!token) return std::nullopt;
	return ChatCredentials{*token, request.platform == "slack" ? std::nullopt : headquarters.discord_guild};
}

namespace {
std::string scope_key(const std::string& platform, const std::string& token, const std::string& subject) {
	return platform + ":" + lapilli::crypto::sha256_hex(token) + ":" + subject;
}
} // namespace

std::optional<std::string> ChatScopeCache::get(const std::string& platform, const std::string& token, const std::string& subject) {
	const std::lock_guard lock(mutex_);
	const auto it = index_.find(scope_key(platform, token, subject));
	if (it == index_.end()) return std::nullopt;
	if (it->second->expires_at > now_ms_()) return it->second->scope;
	entries_.erase(it->second);
	index_.erase(it);
	return std::nullopt;
}

void ChatScopeCache::set(const std::string& platform, const std::string& token, const std::string& subject, const std::string& scope) {
	const std::lock_guard lock(mutex_);
	const auto key = scope_key(platform, token, subject);
	if (const auto it = index_.find(key); it != index_.end()) {
		entries_.erase(it->second);
		index_.erase(it);
	}
	if (entries_.size() >= max_entries_) {
		index_.erase(entries_.front().key);
		entries_.pop_front();
	}
	entries_.push_back({key, scope, now_ms_() + kScopeTtlMs});
	index_[key] = std::prev(entries_.end());
}

lapilli::http::ClientResponse ChatProxy::send(const ChatRequest& request, const std::string& token, const std::string& method, const std::string& url,
	const std::optional<Json>& body, std::int64_t deadline) {
	const auto left = deadline - deps_.now_ms();
	if (left <= 0) throw std::runtime_error("chat provider timed out");
	lapilli::http::ClientRequest out;
	out.method = method;
	out.url = url;
	out.redirect = lapilli::http::RedirectMode::error;
	out.timeout = std::chrono::milliseconds(left);
	out.headers.emplace_back("authorization", (request.platform == "discord" ? "Bot " : "Bearer ") + token);
	out.headers.emplace_back("content-type", "application/json; charset=utf-8");
	if (body) out.body = lapilli::json::stringify(*body);
	return deps_.fetch(out);
}

std::optional<ChatAnswer> ChatProxy::check_discord_scope(const ChatRequest& request, const ChatCredentials& credentials, std::int64_t deadline) {
	if (credentials.workspace_id != request.workspace_id) return refused(403, "guild mismatch");
	std::vector<std::string> channels;
	if (request.path.starts_with("/channels/")) {
		const auto rest = request.path.substr(10);
		channels.push_back(rest.substr(0, rest.find_first_not_of("0123456789")));
	}
	if (request.body) {
		if (const auto parent = org::text_of(*request.body, "parent_id"); parent && !parent->empty()) channels.push_back(*parent);
	}
	for (const auto& id : channels) {
		//URL に載せるので、ID の形でない親は読みに行かずに断る
		if (!is_discord_id(id)) return refused(403, "channel guild mismatch");
		auto guild = scopes_.get("discord", credentials.token, id);
		if (!guild) {
			const auto found = send(request, credentials.token, "GET", std::string(kDiscordApi) + "/channels/" + id, std::nullopt, deadline);
			if (!found.ok()) return refused(found.status, "channel unavailable");
			guild = org::text_of(found.json(), "guild_id");
			if (guild) scopes_.set("discord", credentials.token, id, *guild);
		}
		if (guild != request.workspace_id) return refused(403, "channel guild mismatch");
	}
	return std::nullopt;
}

std::optional<ChatAnswer> ChatProxy::check_slack_scope(const ChatRequest& request, const ChatCredentials& credentials, std::int64_t deadline) {
	auto team = scopes_.get("slack", credentials.token, "auth.test");
	if (!team) {
		const auto found = send(request, credentials.token, "POST", std::string(kSlackApi) + "auth.test", std::nullopt, deadline);
		if (!found.ok()) return refused(found.status, "Slack identity unavailable");
		const auto identity = found.json();
		if (identity.is_object() && identity.value("ok", Json(false)) == true) team = org::text_of(identity, "team_id");
		if (team) scopes_.set("slack", credentials.token, "auth.test", *team);
	}
	return team == request.workspace_id ? std::nullopt : std::optional(refused(403, "Slack workspace mismatch"));
}

ChatAnswer ChatProxy::request(const ChatRequest& request) {
	if (!is_allowed_chat_request(request)) return refused(400, "unsupported chat operation");
	const auto credentials = deps_.credentials(request);
	if (!credentials || credentials->token.empty()) return refused(403, "chat credentials or team scope unavailable");
	const auto deadline = deps_.now_ms() + kDeadlineMs;
	const bool discord = request.platform == "discord";
	if (auto denied = discord ? check_discord_scope(request, *credentials, deadline) : check_slack_scope(request, *credentials, deadline)) return *denied;
	const auto result = send(request, credentials->token, request.method, (discord ? kDiscordApi : kSlackApi) + request.path, request.body, deadline);
	return {result.status, result.body, result.header("retry-after")};
}

} // namespace concordia::actio
