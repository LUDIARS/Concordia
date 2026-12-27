// Domain: runtime-orchestration
// 各自の Nexus が読む事実 (計画の決定 88) を、登録簿・組織・設定・Revisor・PR の記録から集めて口につなぐ。
// Thread-safety: 作る・connect は起動の糸から。つないだ口はどの糸からも呼べる (持ち主がそれぞれ守る)。
#pragma once
#include "config/env.hpp"
#include "http/routes.hpp"
#include "nexus/gate_facts.hpp"
#include "org/store.hpp"
#include "pr/records.hpp"
#include "pr/revisor_repositories.hpp"
#include "projects/registry.hpp"
#include "settings/config_tables.hpp"

#include <functional>
#include <optional>
#include <string>

namespace concordia::app {

struct GateFactsOptions {
	const projects::ProjectCodesRepository* projects = nullptr;	//無ければ事実の口は 503
	org::Store* org = nullptr;	//組織モードのときだけ。無ければチームと部署は空
	settings::ConfigTables* tables = nullptr;
	const config::Env* env = nullptr;
	pr::PrRecordsRepository* prs = nullptr;	//GitHub の PR。無ければ unknown
	std::function<std::vector<pr::RepositoryRecord>()> repositories;	//Revisor の登録
	std::function<std::optional<std::string>(const std::string& id)> local_pr_status;	//Revisor の local PR
	std::function<std::int64_t()> now_ms;
};

class GateFacts {
public:
	explicit GateFacts(GateFactsOptions options);
	//deps.nexus.sites を組み終えた後に 1 度だけ
	void connect(http::RouteDeps& deps, std::function<void(const std::string&)> log);
	nexus::GateFactSources collect();
	std::optional<std::string> pr_status(const nexus::PrReference& reference);

private:
	GateFactsOptions options_;
	nexus::WorkflowRegistry workflows_;
};

} // namespace concordia::app
