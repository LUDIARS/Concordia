// Domain: chat-platforms
// チームの Discord の置き場 (カテゴリ・面・役職・追加のチャンネル) を登録に合わせる (TS 版 src/discord/team-provision.ts・
// team-management-access.ts・team-role-setup.ts。計画の決定 61、P9)。何度行っても同じ形になる。
//   - 覚えているチャンネルが無くなったときだけ、カテゴリの下の同じ名前の物を使うか新しく作る。名前の同じほかのカテゴリは使わない
//   - 「管理」の面は、名簿の管理職以上と Bot だけが見える。作るときに閉じ、毎回名簿と突き合わせて外れた人の許可を消す
//   - 今と同じなら Discord へ書かない
// Thread-safety: 1 つのチームを同時に 2 つの糸から呼ばない (TeamDiscord の列が守る)
#pragma once
#include "org/store.hpp"
#include "teams/guild.hpp"

#include <string>
#include <vector>

namespace concordia::teams {

//名簿で「管理」の面を見られる人 (Discord の利用者 ID)
using ManagementViewers = std::vector<std::string>;

//今の上書きを、見える人だけが見える形へ直す手順
struct AccessPlan {
	std::vector<Overwrite> set;	//書く物 (今と同じ物は入れない)
	std::vector<std::string> remove;	//外す利用者
};
AccessPlan plan_management_access(const std::string& guild_id, const std::string& bot_id, const ManagementViewers& viewers, const std::vector<Overwrite>& current);

//失敗は投げる (次の知らせか起動で続きから行う)
void ensure_team_layout(org::Store& store, const org::Clock& clock, const Guild& guild, const std::string& team_id, const ManagementViewers& viewers);

} // namespace concordia::teams
