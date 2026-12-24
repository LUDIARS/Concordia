// Domain: taskflow
// Cc のタスクの一覧 GET /v1/taskflow/overview の芯。TS 版の次の写し:
//   src/taskflow/overview.ts (行の組み立て・並べ・数え)、actio-overview-cache.ts・actio-overview-cache-policy.ts (写しの持ち方)、
//   actio-store.ts の scanForOverview・loadOverview・document・overviewDocument、subsidiary-scope.ts (組織の絞り込み)
// 行は Actio のタスク (concordia.taskflow.v3) から作る。
// TS 版との違い (計画の決定 39): C++ 版には Cc のセッション・委託の run・PR の記録・実行の状態 (taskflow_task_state) が無いので、
// 担当・セッション・run・PR・チームの欄は null、ci_status は unknown、実行状況は「未着手」(TS 版で何も紐付かない行と同じ)。
// 状態は Actio の status から (TS 版も一覧の状態は Actio の値を使う)。書き込みの直後の写し (record) は C++ 版に書き手が無いので持たない。
#pragma once
#include "actio/binding.hpp"
#include "actio/task_client.hpp"

#include <lapilli/json.hpp>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace concordia::taskflow {

inline constexpr std::int64_t kOverviewFreshMs = 30'000;
inline constexpr std::int64_t kOverviewRetryMs = 5'000;
inline constexpr std::int64_t kOverviewColdWaitMs = 400;
inline constexpr std::size_t kOverviewProjectLimit = 64;

//一覧の 1 件 (TS 版 overviewDocument の写し)
struct OverviewDocument {
	std::string path;	//"actio:<id>"
	std::string repo_path;
	std::string title;
	std::string task;
	std::string project;
	std::string kind;
	std::string status;	//Cc の status
	std::string created;	//createdAt の先頭 10 文字
	std::optional<std::string> issued_by_session_id;
	std::optional<std::string> working_session_id;
	std::optional<std::string> subsidiary_id;
};

//Actio のタスク (parse_workflow_task を通した形) → 一覧の 1 件。セッションの値が壊れていれば ActioError
OverviewDocument overview_document(const actio::Binding& binding, const lapilli::Json& task);

struct OverviewScan {
	std::vector<OverviewDocument> documents;
	std::optional<std::string> partial_reason;
};

//TS 版 loadOverview: 範囲 (project) の紐付けを順に読み、途中までの読み取りが出たらそこで止める
OverviewScan load_overview(const std::function<std::vector<actio::Binding>(const std::optional<actio::BindingScope>&)>& bindings,
	const std::function<actio::OverviewPages(const actio::Binding&)>& list, const std::optional<std::string>& project);

struct OverviewFreshness {
	std::optional<std::string> fetched_at;
	bool refreshing = false;
	bool stale = false;
	std::optional<std::string> refresh_error;
};

struct OverviewView {
	std::vector<OverviewDocument> documents;
	std::optional<std::string> partial_reason;
	OverviewFreshness freshness;
};

//TS 版 ActioOverviewCache: 範囲 (全体か project の小文字) ごとの写し。古ければ 1 本の糸で順に読み直し、待たずに今の写しを返す。
//初めての読み取りだけ 400ms まで待つ。時間切れ・繋がらないなどの失敗では前の写しを残し、範囲の違反などでは捨てる
//Thread-safety: thread-safe (写しと列は mutex_ の中)。例外は stop で、持ち主の 1 本の糸から呼ぶ。再入: load と warn は鍵の外で呼ぶが、stop は呼ばない (自分の糸を待つ)。now は鍵の中で呼ぶ
class OverviewCache {
public:
	using Load = std::function<OverviewScan()>;
	explicit OverviewCache(std::function<std::int64_t()> now, std::function<void(const std::string&)> warn = {});
	~OverviewCache();
	OverviewCache(const OverviewCache&) = delete;
	OverviewCache& operator=(const OverviewCache&) = delete;

	OverviewView read(const std::optional<std::string>& scope, Load load);
	void stop();

private:
	struct Snapshot {
		OverviewScan scan;
		std::int64_t fetched_at = 0;
		bool complete = true;
	};
	struct Entry {
		std::optional<Snapshot> snapshot;
		std::int64_t next_read_at = 0;
		std::optional<std::string> error;
		bool refreshing = false;
	};
	using EntryPtr = std::shared_ptr<Entry>;

	EntryPtr entry_locked(const std::optional<std::string>& scope);
	void refresh(const EntryPtr& entry, const Load& load);
	OverviewView view_locked(const Entry& entry) const;
	void worker();

	std::function<std::int64_t()> now_;
	std::function<void(const std::string&)> warn_;
	std::mutex mutex_;
	std::condition_variable changed_;
	std::list<std::pair<std::optional<std::string>, EntryPtr>> entries_;	//古く使われた順
	std::deque<std::pair<EntryPtr, Load>> queue_;
	bool stopping_ = false;
	std::thread thread_;
};

//GET /v1/taskflow/overview の問い合わせ (TS 版の検査)
struct OverviewQuery {
	std::optional<std::string> project;	//小文字
	std::optional<std::string> status;
	std::optional<std::string> team_id;
	enum class Scope { all, head_office, subsidiary } scope = Scope::all;
	std::string subsidiary_id;
};

//問い合わせを読む。形が違えば error に TS 版と同じ code ("invalid_status" など)
struct OverviewQueryResult {
	std::optional<OverviewQuery> query;
	std::string error;
};
OverviewQueryResult parse_overview_query(std::string_view raw_query);

//TS 版 buildTaskflowOverview の行と、問い合わせでの絞り込み・数え。応答の本体 (generated_at・counts・tasks・partial_reason・
//fetched_at・refreshing・stale・refresh_error) を返す
lapilli::Json overview_response(const OverviewView& view, const OverviewQuery& query, std::int64_t generated_at_seconds);

//GET /v1/taskflow/overview の本体 (TS 版 ActioTaskStore.scanForOverview → buildTaskflowOverview → 絞り込み)。
//範囲 (project) の写しを cache から読み、古ければ bindings・list で読み直す
lapilli::Json read_overview(OverviewCache& cache,
	const std::function<std::vector<actio::Binding>(const std::optional<actio::BindingScope>&)>& bindings,
	const std::function<actio::OverviewPages(const actio::Binding&)>& list, const OverviewQuery& query, std::int64_t generated_at_seconds);

//TS 版 normalizeSubsidiaryId
std::optional<std::string> normalize_subsidiary_id(std::string_view value);

} // namespace concordia::taskflow
