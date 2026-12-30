// Domain: ana-engine
// Genius (判断カードの検索) への参考意見の照会 (W09)。TS 版 src/inquiry/genius-client.ts と decision.ts の要求・応答の形を写す。
//   - 返すのは参考意見だけ。承認・許可・起動を表す値は型に無く、判断カードの回答や完了の根拠には使えない
//   - 失敗・不明・棄権 (似た判断が無い)・矛盾は「意見なし + 理由」。待っている判断はそのまま人に残る
//   - Genius に送るのは分類・人に出す操作・止まった理由だけ。run や人の ID・工程の入力・証跡・資格は受け取る型を持たない。
//     それでも秘密らしい文字列が混ざっていれば、伏せて送るのでなく照会しない
//   - search を渡さなければ、接続先は Excubitor の catalog の GENIUS_URL で、loopback の http だけ。発見と生存確認で 2 秒、検索で 60 秒まで
#pragma once
#include "ana/contract/primitives.hpp"
#include "excubitor/client.hpp"

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::ana {

//TS 版 InquiryCategory (タスク / パートタイマー / 設計 / 権限)
enum class AdviceCategory { task, parttimer, design, authority };

struct AdviceQuestion {
	AdviceCategory category = AdviceCategory::task;
	std::string command;	//人に出す操作 (Text)
	std::string reason;	//止まった理由 (Text)
};

enum class AdviceStance {
	has_precedent,	//似た判断の記録がある (許可という意味ではない)
	suggests_person,	//似た判断は人に回すことを示している
};
std::string_view name_of(AdviceStance value);

struct Advice {
	AdviceStance stance = AdviceStance::suggests_person;
	std::string summary;	//最も近い記録の判断 (Text、表示用)
	std::vector<std::string> basis_refs;	//Genius のカードの ID (近い順、5 件まで)
	std::int64_t observed_at = 0;
};

enum class NoAdviceReason {
	not_sendable,	//送れない文 (形が違う・秘密らしい文字列を含む)
	unavailable,	//見つからない・繋がらない・時間切れ・拒否
	unreadable,	//応答が契約と違う
	no_precedent,	//棄権: 採用できる近さの記録が無い
	contradictory,	//記録どうしが食い違う
};
std::string_view name_of(NoAdviceReason value);

struct NoAdvice {
	NoAdviceReason reason = NoAdviceReason::unavailable;
	std::string detail;	//表示用。応答の本文は載せない
};
using AdviceResult = std::expected<Advice, NoAdvice>;

inline constexpr std::int64_t kGeniusDiscoveryBudgetMs = 2'000;
inline constexpr std::int64_t kGeniusSearchBudgetMs = 60'000;
inline constexpr double kAdviceScoreMin = 0.6;

//CONCORDIA_INQUIRY_SCORE_MIN (0〜1)。無い・範囲の外は既定値 (TS 版の設定 session.inquiry_score_min と同じ)
double advice_score_min(const std::function<std::optional<std::string>(const char*)>& env);

//HTTP のほかの運び方での検索 (chain/genius_link)。/api/clone/query と同じ本文を渡し、同じ形の答えを受け取る。失敗は表示用の理由 (応答の本文は載せない)
using CardSearch = std::function<std::expected<Json, std::string>(const Json& query, std::int64_t budget_ms)>;

struct GeniusDeps {
	const excubitor::ExcubitorClient* excubitor = nullptr;
	excubitor::Fetch fetch;	//空なら lapilli::http::fetch
	std::function<std::int64_t()> steady_ms;	//持ち時間を測る時計。空なら単調時計
	std::function<std::int64_t()> now_ms;	//observed_at。空なら壁時計
	double score_min = kAdviceScoreMin;
	CardSearch search{};	//あれば、発見と HTTP の代わりに使う (excubitor と fetch は要らない)
};

class GeniusAdvisor {
public:
	explicit GeniusAdvisor(GeniusDeps deps);
	//検索が終わるまで待つ (取引の外から呼ぶ)。投げない
	AdviceResult ask(const AdviceQuestion& question) const;

private:
	std::optional<std::string> resolve_url(std::int64_t deadline) const;
	lapilli::http::ClientResponse send(const std::string& method, const std::string& url, std::string body, std::int64_t deadline) const;

	GeniusDeps deps_;
};

//POST /api/clone/query の本文と、その応答の読み方 (I/O なし)
std::optional<Json> advice_query(const AdviceQuestion& question);
AdviceResult read_advice(const Json& response, double score_min, std::int64_t observed_at);

} // namespace concordia::ana
