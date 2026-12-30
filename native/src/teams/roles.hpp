// Domain: chat-platforms
// チームに登録した Discord の役職をメンバーに付け外しする (TS 版 src/team-role-assignments・src/discord/team-role-*.ts。計画の決定 61、P9)。
//   - 扱えるのはチームの設定 discord_role_names に挙げた名前で、権限が無く目立たない役職だけ
//   - 依頼ごとに監査の行を書き、1 人ずつ結果を残す。同じサーバーの依頼は 1 つずつ行う
//   - 変える直前に、チームの設定と役職がまだ同じかを確かめ直す
// Thread-safety: RoleAssigner は thread-safe
#pragma once
#include "org/store.hpp"
#include "teams/guild.hpp"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::teams {

// ---- 判断 ----

//権限が無く、連携の役職でなく、メンションも一覧での分離もしない役職
bool is_safe_role(const Role& role);

struct RoleChoice {
	std::string role_id;
	std::string error;	//role_not_configured | role_not_found | role_name_ambiguous | unsafe_role
};
RoleChoice choose_role(const std::string& name, const std::vector<std::string>& allowed, const std::vector<Role>& roles);

using MemberTags = std::map<std::string, std::vector<std::string>>;	//役職の名前 → 表示名に入る印
enum class TagMatch { matched, ambiguous, unmatched };
//表示名 (ニックネーム、無ければ全体の名前、利用者名) に印が入っているか。2 つ以上の役職に当たれば ambiguous
TagMatch match_member_tag(const Member& member, const MemberTags& tags, const std::string& role_name);

// ---- 依頼 ----

struct TeamRoleSettings {
	std::optional<std::string> subsidiary_id;
	std::vector<std::string> role_names;
	MemberTags member_tags;
	bool operator==(const TeamRoleSettings&) const = default;
};
//teams の行から読む。設定が読めなければ std::runtime_error
TeamRoleSettings role_settings(const Json& team);

struct RoleRequest {
	std::string role_name;
	bool add = true;
	std::vector<std::string> user_ids;
	bool dry_run = false;
};
//誰の依頼か。Discord からなら、その人がその役職を管理できるかを確かめる
struct RoleActor {
	std::string audit_name;	//"discord:<id>" か "http:<名前>"
	std::optional<std::string> discord_user_id;
	std::optional<std::string> discord_guild_id;
};

//status: added | already_has | removed | not_has | not_member | failed
struct MemberResult {
	std::string user_id;
	std::string status;
	std::optional<std::string> reason;	//failed のとき discord_unavailable | discord_denied | bot_cannot_manage_role | role_changed
};
struct RoleOutcome {
	std::string error;	//空でなければ断った
	std::string role_id;
	bool dry_run = false;
	std::vector<MemberResult> results;
};
//TS 版の応答の JSON ({error} か {role_id, dry_run, results})
Json role_outcome_json(const RoleOutcome& outcome);

struct RoleChangeNotice {
	std::string audit_id;
	std::string team_id;
	std::string role_id;
	bool add = true;
	std::vector<MemberResult> results;
};

struct RoleAssignerDeps {
	org::Store* store = nullptr;
	org::Clock clock;
	//そのチームを持つ会社のサーバー (子会社が無効・サーバーが決まっていなければ nullopt)
	std::function<std::optional<Guild>(const std::optional<std::string>& subsidiary_id)> guild_for;
	std::function<void(const RoleChangeNotice& notice)> publish;	//変えた後の知らせ (失敗しても結果は変えない)
};

class RoleAssigner {
public:
	explicit RoleAssigner(RoleAssignerDeps deps) : deps_(std::move(deps)) {}

	RoleOutcome assign(const std::string& team_id, const RoleActor& actor, const RoleRequest& request);

	//表示名の印でメンバーを選んで付ける (付けるだけ)。answer は {dry_run, counts, results} か {error, reason?}
	Json assign_by_tag(const std::string& team_id, const RoleActor& actor, const std::string& role_name, bool dry_run);

private:
	//選んだときの設定から変わっていないか (印で選んだときだけ使う)
	using StillSame = std::function<bool(const TeamRoleSettings&)>;
	RoleOutcome assign_guarded(const std::string& team_id, const RoleActor& actor, const RoleRequest& request, const StillSame& still_same);
	std::optional<TeamRoleSettings> settings_of(const std::string& team_id);
	MemberResult change_member(const Guild& guild, const std::string& user_id, const Role& role, const RoleRequest& request, const std::string& audit_id,
		const std::function<bool()>& still_configured);
	std::shared_ptr<std::mutex> lock_for(const std::string& guild_id);

	RoleAssignerDeps deps_;
	std::mutex locks_mutex_;
	std::map<std::string, std::shared_ptr<std::mutex>> locks_;
};

} // namespace concordia::teams
