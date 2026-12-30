// Domain: gen5-flow
// Gen5 の送り手 (C2) が使う口 (TS 版 src/gen5-flow/application/driver-ports.ts の写しのうち C++ 版に作る分)。
// 状態を読む口 (status_service.hpp、契約 C1) とは別: こちらは書く側。
// LLM を起動する口 (Calliope・実装のセッション・再試遊の起動) は作らない (計画の決定 13)。
#pragma once
#include "gen5/keys.hpp"
#include "gen5/project_config.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace concordia::gen5 {

//変更列の 1 件 (送り手が反応に使う列だけ)
struct ObservedEvent {
	std::string event_key;
	std::string source;
	std::string kind;
	std::string project_code;
	std::optional<std::string> target_key;
	std::string origin;
	std::string summary;
	std::optional<std::string> ref_url;
};

//Gen5 が有効な登録プロジェクト
struct EnabledProject {
	std::string code;
	std::string name;	//登録の project 名
	std::optional<std::string> repo_path;
	ProjectConfig config;
};

class ProjectDirectory {
public:
	virtual ~ProjectDirectory() = default;
	//送信元の綴りを登録コードへ寄せ、Gen5 が有効ならその設定。無効・未登録は nullopt
	virtual std::optional<EnabledProject> by_code(const std::string& raw) const = 0;
	//リポジトリ (URL / owner/repo) から。Gen5 が無効・未登録は nullopt
	virtual std::optional<EnabledProject> by_repository(const std::string& repository) const = 0;
};

//Cc が自分で積む記録 (source = cc)。同じ event_key は積まない
struct EventInput {
	std::string event_key;
	std::string kind;
	std::string project_code;
	std::optional<std::string> target_key;
	std::string origin = "system";
	std::string summary;
	std::optional<std::string> ref_url;
};

class EventWriter {
public:
	virtual ~EventWriter() = default;
	//積んだら true、既にあれば false
	virtual bool record(const EventInput& input) = 0;
};

//段階と周回の判定・ジョブの元の記録の読み取り
class StageLedger {
public:
	virtual ~StageLedger() = default;
	virtual std::optional<std::string> latest_summary(const std::string& project_code, const std::string& kind) const = 0;
	virtual bool has_event(const std::string& event_key) const = 0;
	virtual std::optional<ObservedEvent> find_event(const std::string& event_key) const = 0;
};

//採用から Actio のタスクを作る口 (TS 版 Gen5ActioTaskWriter)。届かないときだけ retryable
struct ActioTaskInput {
	std::string source_ref;
	std::string title;
	std::string description;
};

struct ActioTaskResult {
	bool ok = false;
	std::string task_id;	//ok のとき
	bool retryable = false;	//ok でないとき
	std::string reason;	//ok でないとき (外へ出してよい固定の文)
};

class ActioTaskWriter {
public:
	virtual ~ActioTaskWriter() = default;
	virtual ActioTaskResult create(const EnabledProject& project, const ActioTaskInput& input) = 0;
};

enum class JobState { Pending, Running, Done, Failed };

const char* job_kind_name(JobKind kind);
std::optional<JobKind> parse_job_kind(std::string_view name);
const char* job_state_name(JobState state);

struct Job {
	std::string key;
	JobKind kind = JobKind::Proposal;
	std::string project_code;
	std::string origin_key;
	JobState state = JobState::Pending;
	int attempts = 0;
	std::int64_t next_attempt_at = 0;
	std::optional<std::string> payload;	//ジョブごとの途中の結果 (JSON)
	std::optional<std::string> last_error;
};

struct NewJob {
	std::string key;
	JobKind kind = JobKind::Proposal;
	std::string project_code;
	std::string origin_key;
	std::optional<std::string> payload;
};

//payload を変えるか (TS 版の patch.payload が undefined か)
struct PayloadPatch {
	bool set = false;
	std::optional<std::string> value;
};

class JobStore {
public:
	virtual ~JobStore() = default;
	//新しく積んだら true。同じキーがあれば何もしない
	virtual bool enqueue(const NewJob& job, std::int64_t now) = 0;
	virtual std::vector<Job> due(const std::vector<JobKind>& kinds, std::int64_t now, int limit) = 0;
	//pending → running。取れたら true
	virtual bool claim(const std::string& key, std::int64_t now) = 0;
	virtual void finish(const std::string& key, JobState state, std::int64_t now, const PayloadPatch& payload,
		const std::optional<std::string>& last_error) = 0;
	//running → pending に戻して next_attempt_at に再試行
	virtual void retry(const std::string& key, std::int64_t next_attempt_at, std::int64_t now, int attempts,
		const PayloadPatch& payload, const std::optional<std::string>& last_error) = 0;
	//起動時: 前のプロセスが running のまま残したジョブを pending に戻す (attempts を 1 足す)
	virtual int recover_running(std::int64_t now) = 0;
};

} // namespace concordia::gen5
