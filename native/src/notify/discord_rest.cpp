#include "notify/discord_rest.hpp"

#include "shared/text.hpp"

#include <lapilli/json.hpp>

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
		if (it != parsed->end() && it->is_number()) return static_cast<std::int64_t>(std::ceil(it->get<double>() * 1000));
	}
	if (const auto header = response.header("retry-after")) {
		try {
			return static_cast<std::int64_t>(std::ceil(std::stod(*header) * 1000));
		} catch (const std::exception&) {
			return std::nullopt;
		}
	}
	return std::nullopt;
}

} // namespace

DiscordSendResult DiscordRest::send_message(const std::string& channel_id, const std::string& content,
	const std::optional<std::string>& mention_user_id) const {
	if (config_.token.empty()) return {false, 0, "discord token is not set"};
	if (!is_snowflake(channel_id)) return {false, 0, "invalid channel id"};
	if (mention_user_id && !is_snowflake(*mention_user_id)) return {false, 0, "invalid mention user id"};
	Json body = Json::object();
	body["content"] = clip_keep_lines(content, kDiscordContentMaxChars);
	Json allowed = Json::object();
	allowed["parse"] = Json::array();
	if (mention_user_id) {
		allowed["users"] = Json::array({*mention_user_id});
		body["content"] = "<@" + *mention_user_id + "> " + body["content"].get<std::string>();
		body["content"] = clip_keep_lines(body["content"].get<std::string>(), kDiscordContentMaxChars);
	}
	body["allowed_mentions"] = std::move(allowed);
	ClientRequest request;
	request.method = "POST";
	request.url = config_.api_base + "/channels/" + channel_id + "/messages";
	request.headers.emplace_back("authorization", "Bot " + config_.token);
	request.headers.emplace_back("content-type", "application/json");
	request.body = lapilli::json::stringify(body);
	request.user_agent = "DiscordBot (https://github.com/LUDIARS/Concordia, 1)";
	request.connect_timeout = std::chrono::milliseconds(10000);
	request.timeout = std::chrono::milliseconds(20000);
	request.max_body = 1u << 20;
	for (int attempt = 0; attempt < 2; ++attempt) {
		ClientResponse response;
		try {
			response = fetch_(request);
		} catch (const lapilli::http::FetchError& error) {
			return {false, 0, std::string("discord request failed: ") + lapilli::http::kind_name(error.kind())};
		}
		if (response.ok()) return {true, response.status, {}};
		if (response.status == 429 && attempt == 0) {
			const auto wait = retry_after_ms(response);
			if (wait && *wait >= 0 && *wait <= 5000) {
				sleep_(std::chrono::milliseconds(*wait));
				continue;
			}
		}
		return {false, response.status, "discord responded " + std::to_string(response.status)};
	}
	return {false, 429, "discord responded 429"};
}

} // namespace concordia::notify
