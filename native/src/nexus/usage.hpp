// Domain: nexus-intake
// 全員の Nexus が動かした仕事の使用量 (計画の §9)。本文の読み取り、表 nexus_run_usage、期間ごとの足し上げ。
//   - Nexus の報告 (POST /v1/nexus/usage): 走行 1 本の「始めからの合計」。同じ走行は revision が大きい報告で置き換え、同じか小さければ捨てる
//   - Cc が配った仕事 (task-result の usage): 割り当て 1 件 1 行。同じ割り当ての Nexus の報告があれば、そちらだけを残す
// 契約プランの名前・残量・リセット時刻・会話の本文・ホスト名の欄は無い (知らない鍵は断る)。金額は Nexus が送った組織キーの分だけで、Cc は単価を持たない。
// 表は C++ 版だけの表。時刻は epoch ms、日は日本時間で区切る。
// Thread-safety: UsageStore は thread-safe (org::Store が 1 本にする)。parse_usage_report は状態を持たない。
#pragma once
#include "federation/task_ledger.hpp"
#include "nexus/report_body.hpp"
#include "org/store.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::nexus {

inline constexpr std::int64_t kMaxRunTokens = 1'000'000'000'000;	//走行 1 本の欄ごとの上限 (足しても 64bit を溢れない)
inline constexpr std::int64_t kMaxRunUsd = 100'000;
inline constexpr std::int64_t kFutureSlackMs = 60LL * 60 * 1000;	//拠点の時計の進みを許す幅

struct RunUsage {
	std::string run_id;
	std::int64_t revision = 0;
	std::optional<std::string> assignment_id;
	std::optional<std::string> project_key;
	std::string provider;
	std::optional<std::string> model;
	std::string contract;	//subscription / org-key
	std::string outcome;	//running / done / failed / declined / unknown
	std::optional<std::int64_t> started_at;
	std::int64_t used_at = 0;	//最後に使った時刻。走行の分は全部この日に入れる
	std::optional<std::int64_t> input_tokens;	//nullopt は使用量の分からない仕事
	std::optional<std::int64_t> output_tokens;
	std::optional<std::int64_t> cache_read_tokens;
	std::optional<std::int64_t> cache_creation_tokens;
	std::optional<std::int64_t> cost_micro_usd;	//組織キーだけ
};

struct UsageReport {
	std::vector<RunUsage> runs;	//空の報告は「使った分は無い」の知らせ
};

Parsed<UsageReport> parse_usage_report(std::string_view text, std::int64_t now_ms);

//日本時間の日 (1970-01-01 から数えた日数) と "YYYY-MM-DD"
std::int64_t jst_day(std::int64_t at_ms);
std::string jst_date(std::int64_t day);
//その日を含む週の月曜
std::int64_t jst_week_start(std::int64_t day);
//"YYYY-MM-DD" の日本時間 0 時
std::int64_t jst_day_start_ms(std::int64_t day);

struct UsageSum {
	std::int64_t runs = 0;
	std::int64_t unknown_runs = 0;	//使用量の分からない仕事
	std::int64_t input_tokens = 0;
	std::int64_t output_tokens = 0;
	//ここから下は、送ってきた仕事が 1 件も無ければ nullopt (0 と書かない)
	std::optional<std::int64_t> cache_read_tokens;
	std::optional<std::int64_t> cache_creation_tokens;
	std::optional<std::int64_t> cost_micro_usd;

	UsageSum& operator+=(const UsageSum& other);
	[[nodiscard]] std::int64_t tokens() const { return input_tokens + output_tokens; }
};

//日・拠点・プロジェクト・契約・プロバイダごとに足した 1 行
struct UsageRow {
	std::int64_t day = 0;
	std::string site_id;
	std::optional<std::string> project_key;
	std::string contract;
	std::string provider;
	UsageSum sum;
};

//走行 1 本 (折れ線と、動いている走行の一覧)
struct UsagePoint {
	std::string site_id;
	std::string run_id;
	std::string provider;
	std::int64_t used_at = 0;
	std::int64_t tokens = 0;
};

class UsageStore {
public:
	struct ApplyResult {
		std::size_t accepted = 0;	//新しい走行と、置き換えた走行
		std::size_t ignored = 0;	//revision が今と同じか古い (再送)
	};

	//表が無ければ作る
	explicit UsageStore(lapilli::sqlite::Database db);

	ApplyResult apply(const std::string& site_id, const UsageReport& report, std::int64_t now_ms);
	//Cc が配った仕事の結果。残したら true。動かさずに断った仕事 (declined で使用量なし) は残さない
	bool record_task(const federation::FinishedAssignment& task, std::int64_t now_ms);

	//used_at が [from_ms, until_ms) の分
	std::vector<UsageRow> rows(std::int64_t from_ms, std::int64_t until_ms);
	//使用量の分かる走行だけ (since_ms から後、時刻の順)
	std::vector<UsagePoint> points(std::int64_t since_ms);
	//動いていると報告された走行 (received_since_ms から後に受けた分。新しい順)
	std::vector<UsagePoint> running(std::int64_t received_since_ms);
	//拠点 → 最後に使用量の報告を受けた時刻 (空の報告も数える)
	std::map<std::string, std::int64_t> last_reports();
	//Cc 自身の AI (org_budget_ledger、日本時間の日 from..to)。表が無ければ nullopt
	std::optional<UsageSum> self_usage(std::int64_t from_day, std::int64_t to_day);

private:
	org::Store store_;
};

} // namespace concordia::nexus
