// Domain: bug-bounty
// バグバウンティの文 (TS 版 src/bounty/{messages,fix-task,triage-prompt,triage-result}.ts と src/deploy/service-deployed.ts の報告の節。計画の決定 64、P9)。
// 報告者の書いた文はメンションとリンクにならない形へ崩し、ランナーへ渡すときは使い捨ての区切りの中に資料として置く。
// Thread-safety: thread-safe (入出力なし)
#pragma once
#include "bounty/domain.hpp"

#include <functional>

namespace concordia::bounty {

//報告者へ返す文・権限者への知らせ
std::string inert_text(const std::string& text, std::size_t max = 500);
std::string triage_reply(const Json& report);
std::string deployed_reply(const Json& report);
//kind は triage_escalated・appeal・actio_done・hotfix_failed
std::string authority_notice(const std::string& kind, const std::string& report_id, const std::string& detail = "");

//配備の知らせに載せる、このデプロイで直った報告
struct ResolvedReport {
	std::string id;
	std::string title;
	std::string reporter;	//公開名
};
std::string resolved_section(const std::vector<ResolvedReport>& reports);	//無ければ空

//Actio に積む修正のタスクの題名と説明 (原文は載せない)
std::string fix_task_title(const Json& report);
std::string fix_task_description(const Json& report);

//ランナーへの依頼文 (タスク台帳の上限の 8000 文字に収める)
std::string fix_brief(const Json& report, const std::string& nonce);
std::string triage_brief(const Json& report, const std::vector<Json>& open_reports, const std::string& nonce);

//仕分けの結果
struct TriageResult {
	std::string verdict;
	std::optional<std::string> severity;
	std::optional<std::string> duplicate_of;	//重複先のおおもと
	bool sensitive = true;
	bool self_inflicted = false;
	bool hotfix_eligible = false;
	std::optional<std::string> public_title;
	std::optional<std::string> public_summary;
	std::string reason;
};
using FindReport = std::function<std::optional<Json>(const std::string& id)>;
//重複をたどった先。回っている・深すぎる・無いなら nullopt
std::optional<Json> duplicate_root(const std::string& id, const FindReport& find);
//違う欄があれば invalid_result (details に欄)
TriageResult read_triage_result(const Json& raw, const Json& report, const FindReport& find);
//ランナーの要約から JSON を取り出す (前後の文は落とす)。無ければ null
Json triage_json(const std::string& summary);

//ランナーが返した PR の URL の番号
std::optional<std::string> pull_request_number(const std::string& url);

} // namespace concordia::bounty
