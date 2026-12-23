// Hub のトークン: 本人の分だけの発行・一覧・失効 (/glab-unity-token) と、つなぐときの照合 (TS 版 domain/token-policy.ts・
// application/{token-service,authenticate}.ts、計画の決定 67)。
// 形は glu_ と 32 バイトの乱数の base64url。平文は発行した 1 回だけ返す。
// Thread-safety: thread-safe (状態は HubStore だけ)
#pragma once
#include "unity_hub/store.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::unity_hub {

inline constexpr std::size_t kActiveTokensPerUser = 3;
inline constexpr std::size_t kTokenLabelMax = 64;

enum class TokenState { active, revoked, expired };
std::string_view name_of(TokenState state);
TokenState state_of(const Token& token, std::int64_t now_ms);
bool is_well_formed_token(std::string_view text);
std::string hash_of_token(std::string_view token);
//制御文字と前後の空白を落とし 64 文字まで。空なら nullopt
std::optional<std::string> clean_label(const std::optional<std::string>& raw);

enum class TokenRefusal { wrong_guild, limit_reached, not_found, ambiguous, prefix_too_short };
std::string_view name_of(TokenRefusal reason);

struct IssuedToken {
	std::string plain;
	Token token;
};

//コマンドを打った本人。guild が無いのは DM
struct TokenActor {
	std::string user_id;
	std::optional<std::string> guild_id;
};

class TokenDesk {
public:
	struct Deps {
		HubStore* store = nullptr;
		std::string guild_id;	//GLab のサーバー
		std::function<std::int64_t()> now_ms;
		std::function<std::string()> new_uuid;
		std::function<std::string(std::size_t)> random_bytes;
	};
	explicit TokenDesk(Deps deps) : deps_(std::move(deps)) {}

	template <class T>
	struct Answer {
		std::optional<T> value;
		TokenRefusal refusal = TokenRefusal::not_found;	//value が無いとき
	};
	Answer<IssuedToken> issue(const TokenActor& actor, const std::optional<std::string>& label);
	Answer<std::vector<Token>> list(const TokenActor& actor);	//使える物だけ
	//見せている識別子の前方一致で 1 本。値は失効した物の識別子
	Answer<std::string> revoke(const TokenActor& actor, const std::string& prefix);

private:
	std::vector<Token> active_tokens(const std::string& user_id) const;
	void audit(const TokenActor& actor, const char* operation, std::string_view result, const std::optional<std::string>& token_id = std::nullopt) const;
	Deps deps_;
};

struct Member {
	std::string user_id;
	std::string display_name;
	std::string avatar_url;
};
struct Identity {
	Token token;
	Member member;
};

class Authenticator {
public:
	//GLab のメンバーでなければ nullopt。読めなければ HubError
	using FindMember = std::function<std::optional<Member>(const std::string& user_id)>;
	Authenticator(HubStore& store, FindMember member, std::function<std::int64_t()> now_ms)
		: store_(store), member_(std::move(member)), now_ms_(std::move(now_ms)) {}

	struct Outcome {
		std::optional<Identity> identity;
		//identity が無いとき。left_guild だけ forbidden、ほかは unauthorized
		std::string reason;
		std::optional<Token> token;	//分かっているとき
		[[nodiscard]] ErrorCode code() const { return reason == "left_guild" ? ErrorCode::forbidden : ErrorCode::unauthorized; }
	};
	Outcome authenticate(const std::string& plain) const;
	//つないだ後に使えなくなっていないか
	[[nodiscard]] bool still_active(const Token& token) const;

private:
	HubStore& store_;
	FindMember member_;
	std::function<std::int64_t()> now_ms_;
};

//"Authorization: Bearer <token>" の中身
std::optional<std::string> bearer_token(const std::optional<std::string>& header);

} // namespace concordia::unity_hub
