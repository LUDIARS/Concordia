// Domain: runtime-orchestration
// GitHub の Issue から作業を始める流れの組み立てと寿命 (TS 版 bootstrap/core.ts の githubWorkerDeps と worker.ts。計画の P9-16)。
// 一覧は DB があればいつでも読める。受け付け・追跡 (1 分ごと)・取りこぼしの拾い直し (既定 5 分ごと) は CONCORDIA_GITHUB_ISSUE_RUNS=1 のときだけで、
// 画面の workflow「github」が切なら何もしない。承認待ちは管制カードにする。
// Thread-safety: 1 本の糸で作って止める
#pragma once
#include "control_cards/repository.hpp"
#include "excubitor/client.hpp"
#include "federation/task_ledger.hpp"
#include "github_issues/service.hpp"
#include "http/github_routes.hpp"
#include "shared/periodic.hpp"

#include <functional>
#include <memory>
#include <string>

namespace concordia::app {

struct GithubIssueRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;
	bool enabled = false;
	settings::ConfigTables* config = nullptr;
	const config::Env* env = nullptr;
	const projects::ProjectCodesRepository* projects = nullptr;
	federation::TaskLedger* ledger = nullptr;	//旗が入のとき要る
	control_cards::ControlCardRepository* cards = nullptr;
	std::function<std::vector<pr::LocalPrSummary>()> local_prs;	//審査中の local PR
	std::function<std::optional<excubitor::Service>()> find_revisor;	//Revisor の場所 (枝を送る道具)
	pr::GhRun gh;
	github_issues::Exec exec;
	std::string body_dir;	//Issue の本文の置き場
	std::string settings_url;	//承認する画面
	std::function<void(const std::string&)> log;
};

class GithubIssueRuntime {
public:
	//表を整える。DB の失敗は例外
	explicit GithubIssueRuntime(GithubIssueRuntimeDeps deps);
	~GithubIssueRuntime() { stop(); }

	[[nodiscard]] http::GithubRouteDeps routes();
	[[nodiscard]] std::string describe() const;
	void track();	//1 分ごとの 1 回分
	void poll();	//拾い直しの 1 回分

	void start();
	void stop();

private:
	[[nodiscard]] bool workflow_enabled() const;
	[[nodiscard]] github_issues::Settings settings() const;
	[[nodiscard]] std::optional<github_issues::TaskState> task(const std::string& id) const;
	[[nodiscard]] double poll_minutes() const;
	void sync_cards();

	GithubIssueRuntimeDeps deps_;
	std::unique_ptr<github_issues::Store> store_;
	std::unique_ptr<github_issues::Service> service_;
	std::unique_ptr<shared::Periodic> track_tick_;
	std::unique_ptr<shared::Periodic> poll_tick_;
};

} // namespace concordia::app
