// 保存期間の掃除と DB の手入れ (計画の決定 47、P7k)。TS 版の次の写しのうち、C++ 版が書く表の分:
//   - src/retention/retention-sweep.ts (手順をチャンクに割って繰り返す。1 手順の失敗で他を止めない)
//   - src/db/retention-state-repo.ts (schema_meta の retention.last_success_at)
//   - src/db/retention-expiry-repo.ts の deleteErasureLog (消去の実行記録 privacy_erasure_log。メタデータの保存期間)
//   - src/retention/retention-runtime.ts の流れ (判定 → 掃除 → 全部成功なら時刻を記録 → WAL を TRUNCATE で切り詰める)
//   - src/db/nightly-vacuum.ts (空き領域の割合を読み、10% 以上なら保守窓での VACUUM を勧めるログ。VACUUM はしない)
//   - src/db/wal-guard.ts (PASSIVE の checkpoint の結果と WAL の大きさから、読み手に阻まれた・大きすぎるを判定)
// TS 版の掃除のほかの手順 (chat_messages・conversation_inputs・委託・相談・子会社・単発呼び出し・組織の予算など) と退避ファイルの
// 削除は、C++ 版がその表・ファイルを書かないので持たない (持ち主の段で足す)。ログには件数と手順の名前だけを出す。
#pragma once
#include "retention/policy.hpp"

#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::retention {

//privacy_erasure_log (TS 版 profile-data-purge-migration.ts と同じ DDL)。無ければ作り、あれば列を確かめる
void ensure_privacy_erasure_log_schema(lapilli::sqlite::Database& db);
//schema_meta (TS 版 migration-plan.ts と同じ DDL)
void ensure_schema_meta(lapilli::sqlite::Database& db);

class RetentionSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct RetentionDbStep {
	std::string name;
	std::function<std::int64_t(const RetentionPolicy&)> days;
	//cutoff より古い対象を最大 limit 件消し、消した件数を返す
	std::function<std::int64_t(std::int64_t cutoff_ms, std::int64_t limit)> run;
};

struct RetentionStepResult {
	std::int64_t changed = 0;
	bool truncated = false;
};
struct RetentionSweepResult {
	std::map<std::string, RetentionStepResult> rows;
	std::vector<std::pair<std::string, std::string>> errors;	//(手順, 文)
};
lapilli::Json sweep_result_json(const RetentionSweepResult& result);

inline constexpr std::int64_t kRetentionChunkSize = 500;
inline constexpr std::int64_t kRetentionMaxRowsPerStep = 20000;
RetentionSweepResult run_retention_sweep(const RetentionPolicy& policy, std::int64_t now_ms, const std::vector<RetentionDbStep>& steps,
	std::int64_t chunk = kRetentionChunkSize, std::int64_t max_rows = kRetentionMaxRowsPerStep);

//消去の実行記録の期限切れを最大 limit 件消す (TS 版 deleteErasureLog と同じ文)
std::int64_t delete_expired_erasure_log(lapilli::sqlite::Database& db, std::int64_t cutoff_ms, std::int64_t limit);

std::optional<std::int64_t> read_last_retention_success(lapilli::sqlite::Database& db);
void record_retention_success(lapilli::sqlite::Database& db, std::int64_t now_ms);

//---- DB の手入れ ----
inline constexpr double kVacuumRecommendFreeRatio = 0.1;
inline constexpr std::int64_t kWalJournalSizeLimitBytes = 64LL * 1024 * 1024;
struct FreePageStats {
	std::int64_t freelist_pages = 0;
	std::int64_t page_count = 0;
	double free_ratio = 0;
};
FreePageStats read_free_page_stats(lapilli::sqlite::Database& db);
bool vacuum_recommended(const FreePageStats& stats);

struct WalCheckpointResult {
	std::int64_t busy = 0;
	std::int64_t log = 0;
	std::int64_t checkpointed = 0;
};
struct WalHealth {
	bool starved = false;
	bool oversized = false;
	std::int64_t pending_frames = 0;
};
WalHealth assess_wal_health(const WalCheckpointResult& result, std::int64_t wal_bytes, std::int64_t limit_bytes = kWalJournalSizeLimitBytes);
WalCheckpointResult wal_checkpoint(lapilli::sqlite::Database& db, const char* mode);	//PASSIVE | TRUNCATE

//本体の DB とは別の保管庫 (計画の決定 67)。周期ごとに開き、finish で WAL を切り詰める
struct SideStoreSweep {
	std::vector<RetentionDbStep> steps;	//保管庫を開いたまま持つ
	std::function<void()> finish;
};
struct SideStore {
	std::string name;
	std::function<std::optional<SideStoreSweep>()> open;	//ファイルが無ければ nullopt (作らない)
};

//1 回分 (TS 版 retention-runtime の run): 掃除 → 全部成功なら時刻を記録 → WAL を切り詰める。ログには件数だけ
struct RetentionRunDeps {
	lapilli::sqlite::Database* db = nullptr;
	RetentionPolicy policy;
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> info;
	std::function<void(const std::string&)> warn;
	std::vector<SideStore> side_stores;
};
RetentionSweepResult run_retention_once(const RetentionRunDeps& deps);
//C++ 版の手順 (今は消去の実行記録だけ)
std::vector<RetentionDbStep> retention_db_steps(lapilli::sqlite::Database& db);

} // namespace concordia::retention
