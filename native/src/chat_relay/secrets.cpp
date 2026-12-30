// Domain: discord-chat-relay
#include "chat_relay/secrets.hpp"

#include "line_webhook/targets.hpp"

#include <stdexcept>

namespace concordia::chat_relay {

bool is_secret_field(std::string_view field) {
	return field == "relay_token";
}

std::string secret_key(std::string_view target, std::string_view field) {
	if (!line_webhook::is_name(target)) throw std::invalid_argument("invalid discord chat relay target name");
	return "discord_chat_relay." + std::string(target) + "." + std::string(field);
}

std::optional<std::string> read_relay_token(line_webhook::SettingsStore& store, std::string_view target) {
	if (!line_webhook::is_name(target)) return std::nullopt;
	return line_webhook::read_setting(store, secret_key(target, "relay_token"));
}

bool relay_token_set(line_webhook::SettingsStore& store, std::string_view target) {
	return chat_relay::read_relay_token(store, target).has_value();
}

} // namespace concordia::chat_relay
