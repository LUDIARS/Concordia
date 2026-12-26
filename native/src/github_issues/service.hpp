// Domain: github-issue-workflow
// Issue の受け付け → 承認 → 作業を台帳へ積む → 審査を待つ → GitHub に PR を出す (TS 版 src/github/{dispatch,tracker,publish,worker}.ts。計画の P9-16)。
// TS 版は委託でセッションを起こす。C++ 版は連合のタスク台帳へ、信頼できない入力として積む。モデルの選び方は写さない (ランナーの側で決める)。
// 状態の移り変わりは表の「今の状態が同じなら書く」で 1 度だけ通す。GitHub へのコメントの失敗では状態を戻さない。
// Thread-safety: thread-safe (track は 1 本の糸から)
#pragma once
#include "federation/protocol.hpp"
#include "github_issues/gateway.hpp"
#include "github_issues/store.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::github_issues {

inline constexpr std::int64_t kDeliveryRetentionMs = 7 * 24 * 60 * 60 * 1000LL;
//台帳から消えた作業 (Cc の再起動) の PR を待つ長さ
inline constexpr std::int64_t kLostTaskGraceMs = 2 * 60 * 60 * 1000LL;

//台帳のタスクの今
struct TaskState {
	enum class Kind { running, done, failed, needs_human, rejected };
	Kind kind = Kind::running;
	std::string summary;
};

struct Settings {
	std::string label = "Cc";
	std::vector<std::string> trusted_actors;
	std::string base_branch = "main";
};

struct ServicePorts {
	std::function<std::vector<projects::ProjectCodeRow>()> projects;
	std::function<Settings()> settings;
	//台帳へ積み、タスク ID を返す。approval は人が承認した run だけ
	std::function<std::string(const std::string& project, const std::string& brief, const std::optional<federation::TaskApproval>& approval)> submit;
	std::function<std::optional<std::string>(const std::string& run_id)> card_id;	//承認待ちの管制カードの ID
	std::function<std::optional<TaskState>(const std::string& task_id)> task;	//台帳に無ければ nullopt
	std::function<std::vector<pr::LocalPrSummary>()> local_prs;
	std::function<void(const std::string& repo_path, const std::string& branch, const std::string& actor)> push;
	std::string body_dir;	//Issue の本文の置き場 (TS 版と同じ形のファイル)
	std::function<void(const std::string&)> log;
};

struct Outcome {
	std::string kind;	//dispatched・awaiting_approval・duplicate・rejected・failed
	std::optional<Run> run;
};

struct PollResult {
	int scanned = 0;
	int dispatched = 0;
};

class Service {
public:
	Service(Store& store, Gateway gateway, ServicePorts ports) : store_(store), gateway_(std::move(gateway)), ports_(std::move(ports)) {}

	[[nodiscard]] Store& store() { return store_; }
	[[nodiscard]] Settings settings() const { return ports_.settings(); }

	Outcome dispatch(const Trigger& trigger);
	//ready の run を台帳へ積む。もう誰かが進めていれば duplicate
	Outcome start(const Run& run, const std::optional<std::string>& approved_by = std::nullopt);
	//対象のプロジェクトがまだ使う設定か
	[[nodiscard]] bool is_opted_in(const Run& run) const;
	void comment(const Run& run, const std::string& body) const;

	//受けた後で止まっていた run を進め、動いている run の次の状態を決める。1 分ごと
	void track();
	//webhook の取りこぼしを拾う。ラベルを付けた人が分からない Issue は始めない
	PollResult poll();

private:
	[[nodiscard]] std::string body_path(const Run& run) const;
	[[nodiscard]] std::optional<std::string> verified_body(const Run& run) const;
	//人の承認が要った run の印。要らなかった run なら nullopt
	[[nodiscard]] std::optional<federation::TaskApproval> approval_of(const Run& run, const std::optional<std::string>& approved_by) const;
	Outcome fail(const Run& run, const std::string& expected, const std::string& detail);
	void resume_queued();
	void advance(const Run& run, const std::vector<pr::LocalPrSummary>& local_prs);
	void apply(const Run& run, const Transition& next, const std::string& summary = {});
	void publish(const Run& run, const std::optional<pr::LocalPrSummary>& local_pr);
	void log(const std::string& event, const Run& run, const std::string& more = {}) const;

	Store& store_;
	Gateway gateway_;
	ServicePorts ports_;
};

} // namespace concordia::github_issues
