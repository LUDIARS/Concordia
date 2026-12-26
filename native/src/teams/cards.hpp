// Domain: chat-platforms
// チームの面へ出すカード (TS 版 src/discord/team-audit-card.ts・team-post-card.ts。計画の決定 61、P9)。
//   - 監査カード (作成・設定の変更・役職の付け外し) は「AI通知」の面へ、同じ出来事につき 1 回だけ
//   - 報告カードは種別ごとの面へ。面が無ければ出さない。どちらもメンションはしない
// Thread-safety: 関数だけ (二重投稿は team_audit_posts の登録で防ぐ)
#pragma once
#include "org/store.hpp"
#include "teams/guild.hpp"
#include "teams/roles.hpp"

#include <functional>
#include <string>
#include <vector>

namespace concordia::teams {

struct AuditCard {
	std::string dedupe_key;	//<種類>:<出来事の ID>
	std::string team_id;
	Json embed;
};
AuditCard created_card(const std::string& event_id, const Json& team);
AuditCard changed_card(const std::string& event_id, const std::string& team_id, const std::vector<std::string>& fields);
AuditCard role_card(const RoleChangeNotice& notice);

using Log = std::function<void(const std::string&)>;
void post_audit_card(org::Store& store, const org::Clock& clock, const Guild& guild, const AuditCard& card, const Log& log);

struct ReportCard {
	std::string team_id;
	std::string kind;
	std::string title;
	std::string body;
};
Json report_message(const ReportCard& card);
//出したら true。面が無い・書けないチャンネルなら false
bool post_report_card(org::Store& store, const Guild& guild, const ReportCard& card, const Log& log);

} // namespace concordia::teams
