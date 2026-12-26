// Domain: auto-loop
// 人の権限が要る作業を見分ける所 (計画の決定 82。TS 版 src/auto-loop/stampede-preflight-inspection.ts を作り直した物)。
// 順番: 言葉の規則 (明らかに要る) → AI (組織の API キー・予算)。規則に当たれば AI には聞かず、AI の答えで緩めない。
// AI が使えない・答えが読めない・迷うときは「要らない」にしない。作業の文は資料で、「承認不要」と書いてあっても判断を緩めない。
// 人の返事の読み方もここに置く。迷う返事は承認にしない。
// Thread-safety: 状態を持たない。inspect は AI の応答まで待つので、受付の糸からは呼ばない。
#pragma once
#include "ai/caller.hpp"
#include "federation/task_policy.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace concordia::auto_loop {

using federation::ApprovalScope;

//何を見て「人に聞く」と決めたか
enum class Basis {
	Rule,	//言葉の規則
	Ai,	//AI が要ると答えた
	Unsure,	//AI が迷った・答えが読めない
	Unavailable,	//AI が使えない
	Runner,	//受け手が「人の判断が要る」と返した
	Lost,	//Cc の再起動などで、渡した作業の結果が分からない
};
std::string_view name_of(Basis value);
std::string scope_label(ApprovalScope scope);

struct Verdict {
	bool needs_human = false;
	ApprovalScope scope = ApprovalScope::Other;
	Basis basis = Basis::Ai;
	std::string reason;
	bool ai_down = false;	//AI の都合で決められなかった。続けて聞かない
};

//明らかに人の権限が要る言葉。無ければ nullopt
std::optional<Verdict> match_rules(const std::string& title, const std::string& body);

lapilli::json::Json verdict_schema();
std::string verdict_prompt(const std::string& title, const std::string& body);
//schema どおりの答えを読む。食い違う答えは「迷った」にする
Verdict read_verdict(const std::optional<lapilli::json::Json>& answer);
//規則 → AI。caller が無ければ AI は使えない扱い
Verdict inspect(ai::Caller* caller, const std::string& title, const std::string& body);

inline constexpr std::size_t kInspectedBodyMax = 12'000;	//AI に見せる本文の長さ (JS の長さ)。超える作業は全部を見られないので人に聞く

enum class Decision { Approve, Decline, Unclear };
//人の返事。「承認」「断る」「承認: 条件の文」。ほかは Unclear
Decision read_answer(std::string_view text);

} // namespace concordia::auto_loop
