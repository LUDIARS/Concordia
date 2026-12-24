// Domain: chat-platforms
#include "notify/discord_rest.hpp"

#include "notify/discord_gateway.hpp"
#include "shared/narrow.hpp"
#include "shared/number_text.hpp"
#include "shared/text.hpp"

#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <cmath>
#include <stdexcept>
#include <thread>

namespace concordia::notify {

using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::json::Json;

bool is_snowflake(std::string_view text) {
	if (text.size() < 17 || text.size() > 20) return false;
	for (const char c : text) {
		if (c < '0' || c > '9') return false;
	}
	return true;
}

std::optional<DiscordNotifyConfig> read_discord_notify_env(const std::function<std::optional<std::string>(const char*)>& env) {
	const auto trimmed = [&env](const char* name) -> std::string {
		const auto value = env(name);
		if (!value) return {};
		const auto first = value->find_first_not_of(" \t\r\n");
		if (first == std::string::npos) return {};
		const auto last = value->find_last_not_of(" \t\r\n");
		return value->substr(first, last - first + 1);
	};
	if (trimmed("CONCORDIA_DISCORD_ENABLED") != "1") return std::nullopt;
	DiscordNotifyConfig config;
	config.rest.token = trimmed("CONCORDIA_DISCORD_TOKEN");
	if (config.rest.token.empty()) throw std::invalid_argument("CONCORDIA_DISCORD_ENABLED=1 requires CONCORDIA_DISCORD_TOKEN");
	config.control_channel_id = trimmed("CONCORDIA_DISCORD_CONTROL_CHANNEL_ID");
	if (!is_snowflake(config.control_channel_id)) {
		throw std::invalid_argument("CONCORDIA_DISCORD_ENABLED=1 requires CONCORDIA_DISCORD_CONTROL_CHANNEL_ID (a Discord channel id)");
	}
	if (const auto status = trimmed("CONCORDIA_DISCORD_STATUS_CHANNEL_ID"); !status.empty()) {
		if (!is_snowflake(status)) throw std::invalid_argument("CONCORDIA_DISCORD_STATUS_CHANNEL_ID must be a Discord channel id");
		config.status_channel_id = status;
	}
	if (trimmed("CONCORDIA_DISCORD_GATEWAY") == "1") {
		config.gateway = true;
		const auto guild = trimmed("CONCORDIA_DISCORD_GUILD_ID");
		if (!is_snowflake(guild)) throw std::invalid_argument("CONCORDIA_DISCORD_GATEWAY=1 requires CONCORDIA_DISCORD_GUILD_ID (a Discord guild id)");
		config.guild_id = guild;
		config.gateway_url = trimmed("CONCORDIA_DISCORD_GATEWAY_URL");
		if (!config.gateway_url.empty() && !usable_gateway_url(config.gateway_url)) {
			throw std::invalid_argument("CONCORDIA_DISCORD_GATEWAY_URL must be wss:// or ws://127.0.0.1:<port> (tests)");
		}
		config.register_commands = trimmed("CONCORDIA_DISCORD_REGISTER_COMMANDS") == "1";
	} else if (trimmed("CONCORDIA_DISCORD_REGISTER_COMMANDS") == "1") {
		throw std::invalid_argument("CONCORDIA_DISCORD_REGISTER_COMMANDS=1 needs CONCORDIA_DISCORD_GATEWAY=1");
	}
	const auto base = trimmed("CONCORDIA_DISCORD_API_BASE");
	if (!base.empty()) {
		if (base.rfind("https://", 0) != 0 && base.rfind("http://127.0.0.1:", 0) != 0) {
			throw std::invalid_argument("CONCORDIA_DISCORD_API_BASE must be https:// or http://127.0.0.1:<port> (tests)");
		}
		config.rest.api_base = base;
		while (!config.rest.api_base.empty() && config.rest.api_base.back() == '/') config.rest.api_base.pop_back();
	}
	return config;
}

DiscordRest::DiscordRest(DiscordRestConfig config, Fetch fetch, Sleep sleep)
	: config_(std::move(config)),
	  fetch_(fetch ? std::move(fetch) : Fetch([](const ClientRequest& r) { return lapilli::http::fetch(r); })),
	  sleep_(sleep ? std::move(sleep) : Sleep([](std::chrono::milliseconds d) { std::this_thread::sleep_for(d); })) {}

namespace {

//本文の改行は残したいので clip_text (空白をまとめる) は使わず、コードポイントで詰める
std::string clip_keep_lines(const std::string& text, std::size_t max) {
	std::size_t count = 0;
	std::size_t i = 0;
	std::size_t cut = std::string::npos;
	while (i < text.size()) {
		const unsigned char c = static_cast<unsigned char>(text[i]);
		const std::size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		if (count == max - 1 && cut == std::string::npos) cut = i;
		++count;
		i += len;
	}
	if (count <= max) return text;
	return text.substr(0, cut) + "…";
}

std::optional<std::int64_t> retry_after_ms(const ClientResponse& response) {
	const auto parsed = lapilli::json::try_parse(response.body);
	if (parsed && parsed->is_object()) {
		const auto it = parsed->find("retry_after");
		if (it != parsed->end() && it->is_number()) return shared::saturate_int64(std::ceil(it->get<double>() * 1000));
	}
	if (const auto header = response.header("retry-after")) {
		if (const auto seconds = shared::parse_number(*header)) return shared::saturate_int64(std::ceil(*seconds * 1000));
	}
	return std::nullopt;
}

} // namespace

DiscordCallResult DiscordRest::call(const std::string& method, const std::string& path, const std::optional<Json>& body, const std::string& audit_reason) const {
	ClientRequest request;
	if (!audit_reason.empty()) request.headers.emplace_back("x-audit-log-reason", lapilli::url::encode_uri_component(audit_reason));
	if (body) {
		request.headers.emplace_back("content-type", "application/json");
		request.body = lapilli::json::stringify(*body);
	}
	return perform(method, path, std::move(request));
}

DiscordCallResult DiscordRest::call_multipart(const std::string& method, const std::string& path, const Json& payload,
	std::vector<lapilli::http::FormPart> files) const {
	ClientRequest request;
	std::vector<lapilli::http::FormPart> form{lapilli::http::FormPart{"payload_json", "", "application/json", lapilli::json::stringify(payload)}};
	for (auto& file : files) form.push_back(std::move(file));
	request.form = std::move(form);
	return perform(method, path, std::move(request));
}

std::string DiscordRest::read_attachment(const std::string& url) const {
	const bool local = config_.api_base.starts_with("http://127.0.0.1:") && url.starts_with("http://127.0.0.1:");
	if (!local && !url.starts_with("https://cdn.discordapp.com/") && !url.starts_with("https://media.discordapp.net/")) {
		throw std::runtime_error("Discord report attachment url is not a Discord attachment");
	}
	ClientRequest request;
	request.url = url;
	request.address_policy = local ? lapilli::http::AddressPolicy::allow : lapilli::http::AddressPolicy::public_only;
	request.connect_timeout = std::chrono::milliseconds(10000);
	request.timeout = std::chrono::milliseconds(15000);
	request.max_body = 8u << 20;
	ClientResponse response;
	try {
		response = fetch_(request);
	} catch (const lapilli::http::FetchError& error) {
		throw std::runtime_error(std::string("Discord report attachment could not be read (") + lapilli::http::kind_name(error.kind()) + ")");
	}
	if (!response.ok()) throw std::runtime_error("Discord report attachment could not be read (" + std::to_string(response.status) + ")");
	return response.body;
}

DiscordCallResult DiscordRest::perform(const std::string& method, const std::string& path, ClientRequest request) const {
	auto result = exchange(method, path, std::move(request));
	if (config_.observe) config_.observe({method, path, result.ok, result.status, result.code});
	return result;
}

DiscordCallResult DiscordRest::exchange(const std::string& method, const std::string& path, ClientRequest request) const {
	DiscordCallResult result;
	if (config_.token.empty()) {
		result.error = "discord token is not set";
		return result;
	}
	request.method = method;
	request.url = config_.api_base + path;
	request.headers.emplace_back("authorization", "Bot " + config_.token);
	request.user_agent = "DiscordBot (https://github.com/LUDIARS/Concordia, 1)";
	request.connect_timeout = std::chrono::milliseconds(10000);
	request.timeout = std::chrono::milliseconds(20000);
	request.max_body = 4u << 20;
	for (int attempt = 0; attempt < 2; ++attempt) {
		ClientResponse response;
		try {
			response = fetch_(request);
		} catch (const lapilli::http::FetchError& error) {
			result.status = 0;
			result.error = std::string("discord request failed: ") + lapilli::http::kind_name(error.kind());
			return result;
		}
		result.status = response.status;
		if (response.ok()) {
			result.ok = true;
			result.error.clear();
			if (!response.body.empty()) result.body = lapilli::json::try_parse(response.body);
			return result;
		}
		if (const auto parsed = lapilli::json::try_parse(response.body); parsed && parsed->is_object()) {
			const auto code = parsed->find("code");
			if (code != parsed->end() && code->is_number_integer()) result.code = code->get<std::int64_t>();
		}
		if (response.status == 429 && attempt == 0) {
			const auto wait = retry_after_ms(response);
			if (wait && *wait >= 0 && *wait <= 5000) {
				sleep_(std::chrono::milliseconds(*wait));
				continue;
			}
		}
		result.error = "discord responded " + std::to_string(response.status);
		return result;
	}
	return result;
}

namespace {

Json no_mentions() {
	Json allowed = Json::object();
	allowed["parse"] = Json::array();
	return allowed;
}

std::optional<std::string> message_id(const DiscordCallResult& result) {
	if (!result.body || !result.body->is_object()) return std::nullopt;
	const auto it = result.body->find("id");
	if (it == result.body->end() || !it->is_string() || !is_snowflake(it->get<std::string>())) return std::nullopt;
	return it->get<std::string>();
}

} // namespace

DiscordSendResult DiscordRest::send_message(const std::string& channel_id, const std::string& content,
	const std::optional<std::string>& mention_user_id) const {
	if (config_.token.empty()) return {false, 0, "discord token is not set"};
	if (!is_snowflake(channel_id)) return {false, 0, "invalid channel id"};
	if (mention_user_id && !is_snowflake(*mention_user_id)) return {false, 0, "invalid mention user id"};
	Json body = Json::object();
	body["content"] = clip_keep_lines(content, kDiscordContentMaxChars);
	Json allowed = no_mentions();
	if (mention_user_id) {
		allowed["users"] = Json::array({*mention_user_id});
		body["content"] = "<@" + *mention_user_id + "> " + body["content"].get<std::string>();
		body["content"] = clip_keep_lines(body["content"].get<std::string>(), kDiscordContentMaxChars);
	}
	body["allowed_mentions"] = std::move(allowed);
	const auto sent = call("POST", "/channels/" + channel_id + "/messages", body);
	if (sent.ok) return {true, sent.status, {}};
	return {false, sent.status, sent.error};
}

DiscordMessageResult DiscordRest::send_quiet(const std::string& channel_id, const std::string& content, const std::string& nonce) const {
	if (!is_snowflake(channel_id)) return {false, 0, "invalid channel id", std::nullopt};
	Json body = Json::object();
	body["content"] = clip_keep_lines(content, kDiscordContentMaxChars);
	body["nonce"] = nonce;
	body["enforce_nonce"] = true;
	body["flags"] = kDiscordSuppressNotifications;
	body["allowed_mentions"] = no_mentions();
	const auto sent = call("POST", "/channels/" + channel_id + "/messages", body);
	if (!sent.ok) return {false, sent.status, sent.error, std::nullopt};
	const auto id = message_id(sent);
	if (!id) return {false, sent.status, "discord answered without a message id", std::nullopt};
	return {true, sent.status, {}, id};
}

DiscordEditResult DiscordRest::edit_message(const std::string& channel_id, const std::string& message, const std::string& content) const {
	if (!is_snowflake(channel_id) || !is_snowflake(message)) return {DiscordEditOutcome::failed, 0, "invalid id"};
	Json body = Json::object();
	body["content"] = clip_keep_lines(content, kDiscordContentMaxChars);
	body["allowed_mentions"] = no_mentions();
	const auto sent = call("PATCH", "/channels/" + channel_id + "/messages/" + message, body);
	if (sent.ok) return {DiscordEditOutcome::edited, sent.status, {}};
	if (sent.status == 404 && sent.code == kDiscordUnknownMessage) return {DiscordEditOutcome::gone, sent.status, {}};
	return {DiscordEditOutcome::failed, sent.status, sent.error};
}

DiscordSendResult DiscordRest::delete_message(const std::string& channel_id, const std::string& message) const {
	if (!is_snowflake(channel_id) || !is_snowflake(message)) return {false, 0, "invalid id"};
	const auto sent = call("DELETE", "/channels/" + channel_id + "/messages/" + message, std::nullopt);
	if (sent.ok) return {true, sent.status, {}};
	//もう消えている
	if (sent.status == 404 && sent.code == kDiscordUnknownMessage) return {true, sent.status, {}};
	return {false, sent.status, sent.error};
}

std::optional<std::vector<Json>> DiscordRest::recent_messages(const std::string& channel_id, int limit) const {
	if (!is_snowflake(channel_id) || limit < 1 || limit > 100) return std::nullopt;
	const auto sent = call("GET", "/channels/" + channel_id + "/messages?limit=" + std::to_string(limit), std::nullopt);
	if (!sent.ok || !sent.body || !sent.body->is_array()) return std::nullopt;
	return std::vector<Json>(sent.body->begin(), sent.body->end());
}

std::optional<std::string> DiscordRest::current_user_id() const {
	const auto sent = call("GET", "/users/@me", std::nullopt);
	if (!sent.ok) return std::nullopt;
	return message_id(sent);
}

} // namespace concordia::notify
