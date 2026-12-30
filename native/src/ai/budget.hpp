// Domain: org-key-budget
// Cc 自身が組織の API キーで呼ぶ AI の費用の予算 (計画の決定 71、利用者「費用の上限はCcで動かすAPIのコストの予算作って止めるの以外は不要」)。
// TS 版の組織キー予算 (src/org-budget/) のうち、Cc 自身の呼び出しに要る所だけを写した。
//   - 上限は「組織 (ベンダーごと)」と「Cc 自身」の 2 段。日と月は日本時間で区切る。組織の月の上限が無い間は呼ばない (既定値を持たない)。
//   - 呼ぶ前に最大の費用を予約し、応答の usage で精算する。usage が分からなければ見積もり額のまま確定する。
//     精算できなかった予約は期限を過ぎたら見積もり額で台帳へ移す (分からない費用を少なく数えない)。
//   - 表は TS 版と同じ物 (org_budget_*)。TS 版が書いた会社と人の上限は読まない (見るのはこの 2 段だけ)。台帳の会社の段は本社として書く。
//   - 台帳の session_id に「ai:<機能>」を入れ、何の機能が使ったかを見せる (TS 版は Cc 自身の呼び出しでは空)。
// Thread-safety: thread-safe (org::Store の書き込みのトランザクションで 1 本にする)。
#pragma once
#include "ai/price.hpp"
#include "org/store.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ai {

using lapilli::json::Json;

//nullopt はその単位に上限が無い
struct Limit {
	std::optional<std::int64_t> micro_usd;
	std::optional<std::int64_t> turns;
};
bool fits_within(const Amount& used, const Amount& request, const Limit& limit);

struct PeriodKeys {
	std::string day;	//YYYY-MM-DD
	std::string month;	//YYYY-MM
};
PeriodKeys period_keys(std::int64_t now_ms);

struct OrgLimits {
	Limit day;
	Limit month;
	std::int64_t reserve_micro_usd = 0;	//TS 版の「本社と Cc 自身の取り置き」。C++ 版は会社ごとに配らないので、値を保つだけ
};
struct SelfLimits {
	Limit day;
	Limit month;
};

struct PeriodUsage {
	Amount settled;
	Amount reserved;
};
struct TierUsage {
	PeriodUsage day;
	PeriodUsage month;
};

//数として読む列
const std::vector<std::string>& budget_integer_columns();
//表が無ければ TS 版と同じ形で作り、あれば列を確かめる
void ensure_budget_schema(lapilli::sqlite::Database& db);

struct Reservation {
	std::string id;	//空なら通らなかった
	std::string reason;	//通らなかった理由: stopped・required_limit_missing・uncountable・org_tier・self_tier
	std::string tier;
	[[nodiscard]] bool ok() const { return !id.empty(); }
};

class BudgetStore {
public:
	BudgetStore(org::Store& store, org::Clock clock) : store_(store), clock_(std::move(clock)) {}

	//estimate が無ければ uncountable。通らなければ止めた記録を書く (同じ理由は 1 時間に 1 行)
	Reservation reserve(const std::string& vendor, const std::string& model, const std::string& feature, const std::optional<Amount>& estimate, std::int64_t ttl_ms);
	//1 回だけ効く。model は応答のモデル。空なら予約したモデル
	void settle(const std::string& reservation_id, const std::string& model, const std::optional<Usage>& usage);
	//始めなかった呼び出しの予約を消す。使った分には数えない
	void release(const std::string& reservation_id);
	std::size_t expire();
	//今は 1 回も通らないと分かっているときの理由 (reserve と同じ符号)。何も記録しない
	std::optional<std::string> refusal(const std::string& vendor);

	std::optional<OrgLimits> org(const std::string& vendor);
	std::optional<SelfLimits> self();
	TierUsage usage(const std::string& tier);
	Json stop_switch();	//{stopped, reason, updated_at}
	void put_org(const std::string& vendor, const OrgLimits& limits, const std::string& reason);
	void put_self(const SelfLimits& limits, const std::string& reason);
	void put_stop(bool stopped, const std::string& reason);

	struct Page {
		std::int64_t limit = 50;
		std::int64_t offset = 0;
	};
	struct Rows {
		std::vector<Json> rows;
		std::int64_t total = 0;
	};
	Rows ledger(std::optional<double> since, const std::optional<std::string>& company_tier, const Page& page);
	Rows refusals(std::optional<double> since, const Page& page);
	Rows admin_log(const Page& page);

	//上限の 80%・100% に新しく達した段ごとの知らせの文 (金額は入れない)。印を付けるので、同じ期間には 1 回だけ返す
	std::vector<std::string> due_notices();

private:
	org::Store& store_;
	org::Clock clock_;
};

} // namespace concordia::ai
