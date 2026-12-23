#include "unity_hub/tokens.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::unity_hub {

namespace {

constexpr std::string_view kTokenPrefix = "glu_";
constexpr std::size_t kTokenRandomBytes = 32;
constexpr std::size_t kTokenLength = 4 + 43;
constexpr std::size_t kDisplayPrefixLength = 12;
constexpr std::int64_t kTokenLifeMs = 30LL * 24 * 60 * 60 * 1000;

bool is_space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

} // namespace

std::string_view name_of(TokenState state) {
	switch (state) {
	case TokenState::active: return "active";
	case TokenState::revoked: return "revoked";
	case TokenState::expired: break;
	}
	return "expired";
}

std::string_view name_of(TokenRefusal reason) {
	switch (reason) {
	case TokenRefusal::wrong_guild: return "wrong_guild";
	case TokenRefusal::limit_reached: return "limit_reached";
	case TokenRefusal::ambiguous: return "ambiguous";
	case TokenRefusal::prefix_too_short: return "prefix_too_short";
	case TokenRefusal::not_found: break;
	}
	return "not_found";
}

TokenState state_of(const Token& token, std::int64_t now_ms) {
	if (token.revoked_at) return TokenState::revoked;
	const auto expires = shared::parse_iso_ms(token.expires_at);
	return !expires || *expires <= now_ms ? TokenState::expired : TokenState::active;
}

bool is_well_formed_token(std::string_view text) {
	return text.size() == kTokenLength && text.starts_with(kTokenPrefix) && std::all_of(text.begin() + 4, text.end(), [](char c) {
		return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
	});
}

std::string hash_of_token(std::string_view token) { return lapilli::crypto::sha256_hex(token); }

std::optional<std::string> clean_label(const std::optional<std::string>& raw) {
	if (!raw) return std::nullopt;
	auto text = *raw;
	std::erase_if(text, [](char c) { return (c >= 0 && c < 0x20) || c == 0x7f; });
	text = lapilli::text::js_slice(lapilli::text::js_trim(text), 0, static_cast<long long>(kTokenLabelMax));
	return text.empty() ? std::nullopt : std::optional(std::move(text));
}

std::vector<Token> TokenDesk::active_tokens(const std::string& user_id) const {
	auto tokens = deps_.store->tokens_of(user_id);
	const auto now = deps_.now_ms();
	std::erase_if(tokens, [&](const Token& token) { return state_of(token, now) != TokenState::active; });
	return tokens;
}

void TokenDesk::audit(const TokenActor& actor, const char* operation, std::string_view result, const std::optional<std::string>& token_id) const {
	deps_.store->record({"token", token_id, actor.user_id, std::nullopt, std::nullopt, std::string("token.") + operation, std::string(result)});
}

TokenDesk::Answer<IssuedToken> TokenDesk::issue(const TokenActor& actor, const std::optional<std::string>& label) {
	const auto refuse = [&](TokenRefusal reason) {
		audit(actor, "issue", name_of(reason));
		return Answer<IssuedToken>{std::nullopt, reason};
	};
	if (actor.guild_id != deps_.guild_id) return refuse(TokenRefusal::wrong_guild);
	if (active_tokens(actor.user_id).size() >= kActiveTokensPerUser) return refuse(TokenRefusal::limit_reached);
	const auto now = deps_.now_ms();
	const auto plain = std::string(kTokenPrefix) + lapilli::crypto::base64url_encode(deps_.random_bytes(kTokenRandomBytes));
	Token token{deps_.new_uuid(), hash_of_token(plain), plain.substr(0, kDisplayPrefixLength), actor.user_id, deps_.guild_id, clean_label(label),
		shared::format_iso_ms(now), shared::format_iso_ms(now + kTokenLifeMs), std::nullopt, std::nullopt};
	deps_.store->insert_token(token);
	audit(actor, "issue", "ok", token.id);
	return {IssuedToken{plain, std::move(token)}};
}

TokenDesk::Answer<std::vector<Token>> TokenDesk::list(const TokenActor& actor) {
	if (actor.guild_id != deps_.guild_id) return {std::nullopt, TokenRefusal::wrong_guild};
	return {active_tokens(actor.user_id)};
}

TokenDesk::Answer<std::string> TokenDesk::revoke(const TokenActor& actor, const std::string& prefix) {
	if (actor.guild_id != deps_.guild_id) return {std::nullopt, TokenRefusal::wrong_guild};
	const auto refuse = [&](TokenRefusal reason) {
		audit(actor, "revoke", name_of(reason));
		return Answer<std::string>{std::nullopt, reason};
	};
	const auto wanted = lapilli::text::js_trim(prefix);
	if (lapilli::text::js_length(wanted) < kTokenPrefix.size() + 4) return refuse(TokenRefusal::prefix_too_short);
	auto found = active_tokens(actor.user_id);
	std::erase_if(found, [&](const Token& token) { return !token.display_prefix.starts_with(wanted) && !wanted.starts_with(token.display_prefix); });
	if (found.empty()) return refuse(TokenRefusal::not_found);
	if (found.size() > 1) return refuse(TokenRefusal::ambiguous);
	deps_.store->revoke_token(found.front().id);
	audit(actor, "revoke", "ok", found.front().id);
	return {found.front().display_prefix};
}

Authenticator::Outcome Authenticator::authenticate(const std::string& plain) const {
	if (!is_well_formed_token(plain)) return {std::nullopt, "malformed", std::nullopt};
	auto token = store_.find_token(hash_of_token(plain));
	if (!token) return {std::nullopt, "unknown", std::nullopt};
	const auto state = state_of(*token, now_ms_());
	if (state != TokenState::active) return {std::nullopt, std::string(name_of(state)), std::move(token)};
	auto member = member_(token->user_id);
	if (!member) return {std::nullopt, "left_guild", std::move(token)};
	store_.touch_token(token->id);
	return {Identity{std::move(*token), std::move(*member)}, {}, std::nullopt};
}

bool Authenticator::still_active(const Token& token) const {
	const auto found = store_.find_token(token.hash);
	return found && found->id == token.id && state_of(*found, now_ms_()) == TokenState::active;
}

std::optional<std::string> bearer_token(const std::optional<std::string>& header) {
	if (!header || header->size() < 7 || !lapilli::text::ascii_iequals(header->substr(0, 6), "bearer") || !is_space((*header)[6])) return std::nullopt;
	const auto start = std::find_if_not(header->begin() + 6, header->end(), is_space);
	const auto end = std::find_if(start, header->end(), is_space);
	if (start == end || std::find_if_not(end, header->end(), is_space) != header->end()) return std::nullopt;
	return std::string(start, end);
}

} // namespace concordia::unity_hub
