// Domain: governance
#include "staff/owner_principal.hpp"

#include <cctype>

namespace concordia::staff {

namespace {

//JS の \s に当たる ASCII の空白と、区切りのカンマ・セミコロン
bool is_separator(char c) {
	return c == ',' || c == ';' || c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

bool is_discord_id(std::string_view id) {
	if (id.size() < 5 || id.size() > 32) return false;
	for (const char c : id) {
		if (c < '0' || c > '9') return false;
	}
	return true;
}

bool is_slack_id(std::string_view id) {
	if (id.size() < 3 || id.size() > 32) return false;
	if (id[0] != 'U' && id[0] != 'W') return false;
	for (const char c : id.substr(1)) {
		if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
	}
	return true;
}

std::set<std::string> parse_ids(const std::optional<std::string>& raw, Platform platform, PrincipalField field,
	std::vector<RejectedPrincipalId>& rejected) {
	std::set<std::string> ids;
	if (!raw) return ids;
	const std::string& text = *raw;
	std::size_t at = 0;
	while (at < text.size()) {
		while (at < text.size() && is_separator(text[at])) ++at;
		std::size_t end = at;
		while (end < text.size() && !is_separator(text[end])) ++end;
		if (end > at) {
			std::string token = text.substr(at, end - at);
			const bool ok = platform == Platform::discord ? is_discord_id(token) : is_slack_id(token);
			if (ok) ids.insert(std::move(token));
			else rejected.push_back({field, std::move(token)});
		}
		at = end;
	}
	return ids;
}

std::string_view trim_view(std::string_view text) {
	const auto first = text.find_first_not_of(" \t\n\r\v\f");
	if (first == std::string_view::npos) return {};
	const auto last = text.find_last_not_of(" \t\n\r\v\f");
	return text.substr(first, last - first + 1);
}

} // namespace

std::string_view platform_name(Platform platform) {
	return platform == Platform::discord ? "discord" : "slack";
}

std::optional<Platform> parse_platform(std::string_view value) {
	if (value == "discord") return Platform::discord;
	if (value == "slack") return Platform::slack;
	return std::nullopt;
}

std::string_view input_authority_name(InputAuthority authority) {
	switch (authority) {
	case InputAuthority::owner: return "owner";
	case InputAuthority::trusted: return "trusted";
	case InputAuthority::other: return "other";
	}
	return "other";
}

std::string_view principal_field_name(PrincipalField field) {
	switch (field) {
	case PrincipalField::owner_discord_ids: return "ownerDiscordIds";
	case PrincipalField::owner_slack_ids: return "ownerSlackIds";
	case PrincipalField::trusted_discord_ids: return "trustedDiscordIds";
	case PrincipalField::trusted_slack_ids: return "trustedSlackIds";
	}
	return "";
}

std::string_view principal_field_env(PrincipalField field) {
	switch (field) {
	case PrincipalField::owner_discord_ids: return "CONCORDIA_OWNER_DISCORD_IDS";
	case PrincipalField::owner_slack_ids: return "CONCORDIA_OWNER_SLACK_IDS";
	case PrincipalField::trusted_discord_ids: return "CONCORDIA_TRUSTED_INPUT_DISCORD_IDS";
	case PrincipalField::trusted_slack_ids: return "CONCORDIA_TRUSTED_INPUT_SLACK_IDS";
	}
	return "";
}

const std::set<std::string>& OwnerPrincipal::owners(Platform platform) const {
	return platform == Platform::discord ? owner_discord : owner_slack;
}

const std::set<std::string>& OwnerPrincipal::trusted(Platform platform) const {
	return platform == Platform::discord ? trusted_discord : trusted_slack;
}

OwnerPrincipal parse_owner_principal(const OwnerPrincipalSource& source) {
	OwnerPrincipal principal;
	principal.owner_discord = parse_ids(source.owner_discord_ids, Platform::discord, PrincipalField::owner_discord_ids, principal.rejected);
	principal.owner_slack = parse_ids(source.owner_slack_ids, Platform::slack, PrincipalField::owner_slack_ids, principal.rejected);
	principal.trusted_discord = parse_ids(source.trusted_discord_ids, Platform::discord, PrincipalField::trusted_discord_ids, principal.rejected);
	principal.trusted_slack = parse_ids(source.trusted_slack_ids, Platform::slack, PrincipalField::trusted_slack_ids, principal.rejected);
	return principal;
}

bool has_any_owner(const OwnerPrincipal& principal) {
	return !principal.owner_discord.empty() || !principal.owner_slack.empty();
}

std::vector<std::string> owner_ids_of(const OwnerPrincipal& principal, Platform platform) {
	const auto& ids = principal.owners(platform);
	return {ids.begin(), ids.end()};
}

InputAuthority resolve_input_authority(const OwnerPrincipal& principal, Platform platform, std::string_view user_id) {
	const std::string id(trim_view(user_id));
	if (id.empty()) return InputAuthority::other;
	if (principal.owners(platform).count(id) != 0) return InputAuthority::owner;
	if (principal.trusted(platform).count(id) != 0) return InputAuthority::trusted;
	return InputAuthority::other;
}

InputAuthorityResolver bind_input_authority(OwnerPrincipal principal) {
	return [principal = std::move(principal)](Platform platform, std::string_view user_id) {
		return resolve_input_authority(principal, platform, user_id);
	};
}

bool is_owner_by(const InputAuthorityResolver& resolver, Platform platform, std::string_view user_id) {
	return resolver && resolver(platform, user_id) == InputAuthority::owner;
}

OwnerPrincipal read_owner_principal(const config::Env& env) {
	OwnerPrincipalSource source;
	source.owner_discord_ids = env.get(principal_field_env(PrincipalField::owner_discord_ids));
	source.owner_slack_ids = env.get(principal_field_env(PrincipalField::owner_slack_ids));
	source.trusted_discord_ids = env.get(principal_field_env(PrincipalField::trusted_discord_ids));
	source.trusted_slack_ids = env.get(principal_field_env(PrincipalField::trusted_slack_ids));
	return parse_owner_principal(source);
}

OwnerPrincipal load_owner_principal(const config::Env& env, const std::function<void(const std::string&)>& warn) {
	auto principal = read_owner_principal(env);
	for (const auto& rejected : principal.rejected) {
		warn("owner principal: " + std::string(principal_field_env(rejected.field)) + " has an invalid user id; ignored");
	}
	if (!has_any_owner(principal)) {
		warn("owner principal: " + std::string(principal_field_env(PrincipalField::owner_discord_ids)) + " / " +
			std::string(principal_field_env(PrincipalField::owner_slack_ids)) +
			" are unset; no one can spawn, control, merge, approve or answer (fail-closed)");
	}
	return principal;
}

} // namespace concordia::staff
