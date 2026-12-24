// Domain: chat-platforms
// リアクション操作ごとの権限と、設定の画面からの上書き (TS 版 src/platform/reaction-workflow-capability.ts と
// src/admin/workflow-settings.ts・src/shared/reaction-workflow-readiness.ts の写し。計画の決定 71)。
//   権限     リアクションは誰でも押せるが、中身が起動やマージなら改めて権限を問う
//   上書き   schema_meta の admin.reaction_action_policies ({操作: {subsidiary?, capability?}}) と admin.reaction_emoji_overrides ({絵文字: 操作})
// Thread-safety: 純関数。書く側は ConfigOps のトランザクションの中
#pragma once
#include "reactions/vocabulary.hpp"
#include "settings/config_tables.hpp"
#include "staff/roles.hpp"

namespace concordia::reactions {

//設定の画面から割り当てられる権限
const std::vector<std::string>& policy_capabilities();
bool is_fixed_policy(std::string_view action);	//powershell-run。設定で緩められない
//求める権限。要らなければ nullopt
std::optional<staff::StaffCapability> required_capability(const std::string& action, const Json& policies);
bool subsidiary_allowed(const std::string& action, const Json& policies);
Json policy_defaults(const std::string& action);	//{subsidiary, capability}
std::string denial_message(const std::string& action, staff::StaffCapability capability);

Json emoji_overrides(const settings::ConfigReader& reader);
Json action_policies(const settings::ConfigReader& reader);	//壊れた値は落とす
void set_emoji_override(settings::ConfigOps& ops, const std::string& emoji, const std::string& action);
void remove_emoji_override(settings::ConfigOps& ops, const std::string& emoji);
//patch に無い項目は変えず、null は既定へ戻す
void set_action_policy(settings::ConfigOps& ops, const std::string& action, const Json& patch);
void set_enabled(settings::ConfigOps& ops, bool value);

//点けても、権限の要る操作を行える人が居なければ警告する
Json readiness(bool enabled, std::int64_t discord_count, std::int64_t slack_count);

} // namespace concordia::reactions
