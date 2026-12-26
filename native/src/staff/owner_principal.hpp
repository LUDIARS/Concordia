// Domain: governance
// Cc の持ち主 (owner principal) と、持ち主が許した相手の識別 (TS 版 src/staff/owner-principal.ts と
// owner-principal-env.ts の写し)。
// 持ち主と許した相手は env だけで決め、設定画面・API・AI セッションからは変えられない。未設定なら誰も持ち主にならない
// (fail-closed)。社員名簿の役職は持ち主の判定に使わない。
//   owner   … 持ち主。自分の Cc のすべての操作ができる。
//   trusted … 持ち主が許した相手。起動・承認・回答・操作の権限は持たない (入力の保留の扱いは入口が決める)。
//   other   … それ以外。
#pragma once
#include "config/env.hpp"

#include <array>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::staff {

enum class Platform { discord, slack };

inline constexpr std::array<Platform, 2> kPlatforms = {Platform::discord, Platform::slack};

std::string_view platform_name(Platform platform);
std::optional<Platform> parse_platform(std::string_view value);

enum class InputAuthority { owner, trusted, other };

std::string_view input_authority_name(InputAuthority authority);

//env の項目 (TS 版の OwnerPrincipalSource のキー)
enum class PrincipalField { owner_discord_ids, owner_slack_ids, trusted_discord_ids, trusted_slack_ids };

std::string_view principal_field_name(PrincipalField field);
//その項目を読む env の名前
std::string_view principal_field_env(PrincipalField field);

struct RejectedPrincipalId {
	PrincipalField field;
	std::string value;
	bool operator==(const RejectedPrincipalId&) const = default;
};

//生の指定 (カンマ・空白・セミコロン区切り)
struct OwnerPrincipalSource {
	std::optional<std::string> owner_discord_ids;
	std::optional<std::string> owner_slack_ids;
	std::optional<std::string> trusted_discord_ids;
	std::optional<std::string> trusted_slack_ids;
};

struct OwnerPrincipal {
	std::set<std::string> owner_discord;
	std::set<std::string> owner_slack;
	std::set<std::string> trusted_discord;
	std::set<std::string> trusted_slack;
	std::vector<RejectedPrincipalId> rejected;

	[[nodiscard]] const std::set<std::string>& owners(Platform platform) const;
	[[nodiscard]] const std::set<std::string>& trusted(Platform platform) const;
};

using InputAuthorityResolver = std::function<InputAuthority(Platform, std::string_view)>;

//形式の違う ID は持ち主にも許した相手にもせず、rejected に残す (Discord は 5〜32 桁の数字、Slack は U / W と英大文字・数字)
OwnerPrincipal parse_owner_principal(const OwnerPrincipalSource& source);
bool has_any_owner(const OwnerPrincipal& principal);
//その platform の持ち主の ID (通知の宛先に使う)
std::vector<std::string> owner_ids_of(const OwnerPrincipal& principal, Platform platform);
//持ち主と許した相手の両方に載っていれば持ち主を優先する。空の ID は other
InputAuthority resolve_input_authority(const OwnerPrincipal& principal, Platform platform, std::string_view user_id);
InputAuthorityResolver bind_input_authority(OwnerPrincipal principal);
//判定器が無ければ持ち主ではない (fail-closed)
bool is_owner_by(const InputAuthorityResolver& resolver, Platform platform, std::string_view user_id);

//4 つの CONCORDIA_* だけを読む
OwnerPrincipal read_owner_principal(const config::Env& env);
//起動時に読み、持ち主が居ないこと・形式違いの ID を warn で知らせる (文言は TS 版と同じ)
OwnerPrincipal load_owner_principal(const config::Env& env, const std::function<void(const std::string&)>& warn);

} // namespace concordia::staff
