// Domain: conflux-integration
// Revisor のマージの観測と、Conflux へのフック・マージ後の再試遊の受付 (P7e)。TS 版の次の写し:
//   - src/conflux/config.ts の CONCORDIA_CONFLUX_INTEGRATIONS・CONCORDIA_MERGE_PLAYTEST_RETURN・CONFLUX_URL / CONFLUX_HOOK_TOKEN
//     (宛先・名乗り・ビルドの走り手の env はセッションの起動とビルドに使うもので、C++ 版は読まない)
//   - src/conflux/policy.ts の integrationEvent、merge-return-policy.ts、merge-return-repository.ts、merge-return-service.ts
//   - src/conflux/merge-observer.ts・merge-poller.ts・worker.ts のフックの配送 (ビルドの取り出しは写さない)
//   - src/conflux/repository.ts のフックの outbox (enqueue・hasHook・pendingHooks・finishHook)
//   - 移行 152 の conflux_hook_outbox と 153 の merge_playtest_returns・merge_playtest_return_projects の DDL
// C++ 版の違い (決定 41):
//   - マージ後の再試遊は agent "ingenium" (Gen5 の送り手がローカルで起こす) だけを受ける。Muse などへの指令 (C1 の指令の橋) は
//     写していないので、ほかの agent は設定の誤りとして起動を止める (exit 2)
//   - build: true は Conflux のビルドの走り手が無いので build_rejected (build_not_enabled) として残す (TS 版で走り手の無い
//     プロジェクトと同じ記録)
//   - 自律ループの遮断器は autonomous_loop_breaker の行を読むだけ (表が無ければ CLOSED)。冷却の後の自動の閉じは書かない
#pragma once
#include "pr/revisor.hpp"

#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::conflux {

// ---- 設定 (config.ts) ----

class ConfluxConfigError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct IntegrationBinding {
	std::string pr_id;
	std::string project_code;
	std::string repository;
	std::string decision_id;
	std::string commit;
};

struct MergeReturnSettings {
	std::vector<std::string> platforms;
	std::string agent = "muse";
	bool build = true;
};

struct ConfluxHook {
	std::string base;	//末尾の / を除いた URL
	std::string token;
};

struct ConfluxConfig {
	std::vector<IntegrationBinding> integrations;
	std::map<std::string, MergeReturnSettings> merge_returns;
	std::optional<ConfluxHook> hook;
	//どれかが設定されているか (どれも無ければ観測を起こさない)
	[[nodiscard]] bool any() const { return !integrations.empty() || !merge_returns.empty() || hook.has_value(); }
};

//TS 版 readConfluxConfig (形が違えば "Invalid <KEY>")。C++ 版は ingenium 以外の agent も ConfluxConfigError にする
ConfluxConfig read_conflux_config(const std::function<std::optional<std::string>(const char*)>& env);

// ---- 判断 (policy.ts・merge-return-policy.ts) ----

struct MergeReturnTarget {
	std::string project_code;
	std::string merge_commit_sha;
	std::string branch;
};

//queued | disabled | duplicate | breaker_open
std::string decide_merge_return(bool duplicate, bool enabled, bool breaker_open);
std::string merge_return_key(const MergeReturnTarget& target);
bool is_merge_commit(const std::optional<std::string>& sha);
//JSON.stringify([projectCode, prId, sha])
std::string merge_observation_key(const std::string& project_code, const std::string& pr_id, const std::string& sha);

struct IntegrationPr {
	std::string id;
	std::string status;
	std::string repository;
	std::string head_sha;
};
//マージ済み・同じリポジトリ (大小を区別しない)・head が commit で始まるときだけ本文を返す
std::optional<lapilli::Json> integration_event(const IntegrationBinding& binding, const IntegrationPr& pr);

// ---- 記録 (merge-return-repository.ts・repository.ts のフック) ----

class ConfluxSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//無ければ TS 版と同じ DDL で作る (152 の outbox → 153 の列と索引・表)。あれば列を確かめる
void ensure_conflux_schema(lapilli::sqlite::Database& db);

struct MergeReturnRecord {
	std::string project_code;
	std::string merge_commit_sha;
	std::string branch;
	std::string observation_key;
	std::string status;	//queued | disabled | duplicate | breaker_open | build_rejected
	std::optional<std::string> reason;
	std::optional<std::string> build_key;
	std::optional<std::string> instruction_id;
	std::int64_t observed_at = 0;
};

struct BreakerState {
	bool open = false;
	std::optional<std::string> reason;
};

//autonomous_loop_breaker (id = 1) を読む。表か行が無ければ CLOSED
BreakerState read_breaker(lapilli::sqlite::Database& db, std::int64_t now_ms);

struct PendingHook {
	std::string key;
	std::string path;
	std::string payload;
	std::int64_t attempts = 0;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class MergeReturnStore {
public:
	explicit MergeReturnStore(lapilli::sqlite::Database db);

	std::optional<MergeReturnRecord> find(const std::string& observation_key);
	std::map<std::string, std::int64_t> sync_enabled_projects(const std::vector<std::string>& codes, std::int64_t now);
	//TS 版 MergeReturnService.observe (書き込みのトランザクションの中で判断して記録する)。既に記録があれば nullopt
	std::optional<MergeReturnRecord> observe(const std::string& observation_key, const MergeReturnTarget& target,
		const std::optional<MergeReturnSettings>& settings, std::int64_t now);
	std::vector<MergeReturnRecord> recent();

	void enqueue_hook(const std::string& key, const std::string& path, const lapilli::Json& payload);
	bool has_hook(const std::string& key);
	std::vector<PendingHook> pending_hooks(std::int64_t now);
	//retry_ms が nullopt なら届いた、あれば attempts + 1 と次の時刻と失敗の理由
	void finish_hook(const std::string& key, std::int64_t now, std::optional<std::int64_t> retry_ms, const std::string& reason);

private:
	lapilli::sqlite::Database db_;
	std::mutex mutex_;
};

// ---- 観測 (merge-observer.ts) ----

struct ObserverProject {
	std::string code;
	std::optional<std::string> repo_origin;
};

struct MergeObserverDeps {
	std::map<std::string, std::int64_t> enabled_at;
	MergeReturnStore* store = nullptr;
	std::function<std::optional<MergeReturnSettings>(const std::string& code)> settings;
	std::function<std::vector<ObserverProject>()> list_projects;
	std::function<std::optional<ObserverProject>(const std::string& origin)> find_project_by_repo_origin;
	std::function<std::optional<pr::LocalPr>(const std::string& id)> pull_request;
	std::function<std::vector<pr::LocalPr>(std::int64_t since)> list_merges;
	std::function<void(const std::string&)> report;
	std::function<std::int64_t()> now;
	//記録が確定した後の知らせ (Gen5 の送り手の merge_return)。失敗は受付を変えない
	std::function<void(const MergeReturnRecord&)> on_recorded;
};

class MergeObserver {
public:
	explicit MergeObserver(MergeObserverDeps deps);
	//TS 版 recordObservedMerge (扱いが決まったら true、まだ材料が揃わなければ false)
	bool observe(const pr::LocalPr& pr);
	//有効なプロジェクトがあるか (TS 版 discover が undefined でないか)
	[[nodiscard]] bool can_discover() const;
	void discover(const std::atomic<bool>& stopping);

private:
	bool is_old(const pr::LocalPr& pr, const std::string& project) const;
	MergeObserverDeps deps_;
};

// ---- 巡回と配送 (merge-poller.ts・worker.ts) ----

inline constexpr std::int64_t kMergePollIntervalMs = 60000;
inline constexpr std::int64_t kHookTimeoutMs = 5000;

struct ConfluxWorkerDeps {
	MergeReturnStore* store = nullptr;
	std::vector<IntegrationBinding> integrations;
	std::function<std::optional<pr::LocalPr>(const std::string& id)> pull_request;
	MergeObserver* observer = nullptr;	//無ければマージの受付はしない
	std::optional<ConfluxHook> hook;
	std::function<void(const std::string&)> warn;
	pr::RevisorFetch fetch;
	std::function<std::int64_t()> now;
};

//Thread-safety: thread-compatible (tick は 1 本の糸から。poll_now と stop だけはどの糸からでも呼べる)。再入: 呼び返しから tick を呼ばない
class ConfluxWorker {
public:
	explicit ConfluxWorker(ConfluxWorkerDeps deps);
	//2 秒ごとに呼ぶ (マージの巡回は 60 秒に 1 回)
	void tick();
	//次の tick でマージの巡回を待たずに回す (Revisor の知らせの受け口が merged を受けたとき)
	void poll_now();
	void stop() { stopping_ = true; }

private:
	void poll_merges();
	void check_binding(const IntegrationBinding& binding);
	void deliver();

	ConfluxWorkerDeps deps_;
	std::atomic<bool> stopping_{false};
	std::atomic<std::int64_t> next_check_{0};
	std::set<std::string> observed_;
};

//配送の次の試みまでの間 (TS 版 Math.min(60000 * 2 ** Math.min(attempts, 6), 3600000))
std::int64_t hook_retry_ms(std::int64_t attempts);

} // namespace concordia::conflux
