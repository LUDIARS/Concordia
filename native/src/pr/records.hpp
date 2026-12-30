// Domain: governance
// PR の記録 (pr_records) と Revisor の設定 (revisor_config) の表 (TS 版 src/db/pr-records-repo.ts と
// src/db/revisor-config-repo.ts の読み書き、src/db/schema.ts の baseline 41・移行 42・47 の写し)。
//   - 表が無ければ TS 版と同じ DDL で作る (baseline の CREATE TABLE → 移行 42 の head_sha → 索引)。あれば列を確かめるだけ
//     (足りなければ PrSchemaError。TS 版の移行を先に当てる)
//   - upsert_from_stat・reconcile は書き込みのトランザクション (BEGIN IMMEDIATE) の中で読んでから書く (TS 版 inWriteTransaction)
//   - 行は TS 版の SELECT * と同じ列の順で JSON にする (head_sha は移行 42 で足した最後の列)
#pragma once
#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::pr {

class PrSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//pr_records と revisor_config を作る (無ければ) か列を確かめる
void ensure_pr_schema(lapilli::sqlite::Database& db);

struct PrRecord {
	std::int64_t id = 0;
	std::string repo_origin;
	std::optional<std::string> repo_path;
	std::int64_t number = 0;
	std::string title;
	std::optional<std::string> url;
	std::optional<std::string> head_branch;
	std::optional<std::string> base_branch;
	std::string state;	//draft | open | merged | closed
	std::string ci_status;	//unknown | pending | success | failure
	std::string review_state;	//none | needs_review | reviewing | approved | changes_requested
	std::optional<std::string> author_session_id;
	std::optional<std::string> persona_id;
	std::optional<std::string> persona_name;
	std::optional<std::int64_t> additions;
	std::optional<std::int64_t> deletions;
	std::optional<std::int64_t> changed_files;
	std::optional<std::string> note;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
	std::optional<std::int64_t> merged_at;
	std::optional<std::int64_t> closed_at;
	std::optional<std::string> head_sha;
};

//TS 版の行の JSON (SELECT * の列の順)
lapilli::Json record_json(const PrRecord& row);
lapilli::Json records_json(const std::vector<PrRecord>& rows);

//TS 版 UpsertFromStatInput (nullopt は undefined / null のどちらも「渡さない」と同じ扱い)
struct UpsertInput {
	std::string repo_origin;
	std::int64_t number = 0;
	std::optional<std::string> title;
	std::optional<std::string> url;
	std::optional<std::string> head_branch;
	std::optional<std::string> head_sha;
	std::optional<std::string> base_branch;
	std::optional<std::string> repo_path;
	std::optional<std::string> author_session_id;
	std::optional<std::string> persona_id;
	std::optional<std::string> persona_name;
};

//外側の nullopt は undefined (触らない)、内側の nullopt は null (NULL にする)
template <class T>
using Patch = std::optional<std::optional<T>>;

//TS 版 ReconcileInput
struct ReconcileInput {
	std::string repo_origin;
	std::int64_t number = 0;
	std::optional<std::string> title;	//"" は触らない
	Patch<std::string> url;
	Patch<std::string> head_branch;
	Patch<std::string> head_sha;
	Patch<std::string> base_branch;
	std::optional<std::string> state;
	std::optional<std::string> ci_status;
	std::optional<std::string> review_state;
	Patch<std::int64_t> additions;
	Patch<std::int64_t> deletions;
	Patch<std::int64_t> changed_files;
	Patch<std::int64_t> merged_at;
	Patch<std::int64_t> closed_at;
};

struct ListOptions {
	std::vector<std::string> states;	//空なら絞らない
	std::optional<std::string> repo_origin;	//空文字も絞らない (TS 版の truthy)
	std::optional<std::string> author_session_id;
	std::optional<std::int64_t> limit;	//1〜500 に丸める。既定 200
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: now_sec は鍵の中で呼ぶので、そこから呼び返さない
class PrRecordsRepository {
public:
	//now_sec が空なら壁時計 (秒)
	explicit PrRecordsRepository(lapilli::sqlite::Database db, std::function<std::int64_t()> now_sec = {});

	std::optional<PrRecord> find_by_key(const std::string& repo_origin, std::int64_t number);
	//新規は open / unknown / needs_review で入れる。既存は欠けた属性だけ補い、state は触らない
	PrRecord upsert_from_stat(const UpsertInput& input);
	//既存の行だけを更新する。行が無い・変える欄が無ければ false
	bool reconcile(const ReconcileInput& input);
	//open / draft を更新の新しい順
	std::vector<PrRecord> list_active();
	//merged を COALESCE(merged_at, updated_at) の新しい順で limit 件
	std::vector<PrRecord> list_recently_merged(std::int64_t limit = 10);
	std::vector<PrRecord> list(const ListOptions& options);
	//open / draft の行を持つ repo_origin
	std::vector<std::string> distinct_active_origins();

private:
	std::optional<PrRecord> find_locked(const std::string& repo_origin, std::int64_t number);
	std::int64_t now() const;

	lapilli::sqlite::Database db_;
	std::function<std::int64_t()> now_sec_;
	std::mutex mutex_;
};

//revisor_config の key/value (TS 版 RevisorConfigRepo の get。書き込みは P7e)
//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class RevisorConfigRepository {
public:
	explicit RevisorConfigRepository(lapilli::sqlite::Database db);
	std::optional<std::string> get(const std::string& key);

private:
	lapilli::sqlite::Database db_;
	std::mutex mutex_;
};

} // namespace concordia::pr
