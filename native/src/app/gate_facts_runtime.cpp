// Domain: runtime-orchestration
#include "app/gate_facts_runtime.hpp"

#include "admin/admin_settings.hpp"

namespace concordia::app {

namespace {

std::vector<nexus::RepositoryWorkflow> workflow_rows(const std::vector<pr::RepositoryRecord>& records) {
	std::vector<nexus::RepositoryWorkflow> out;
	out.reserve(records.size());
	for (const auto& record : records) out.push_back({record.repository, record.workflow});
	return out;
}

std::vector<nexus::TeamFacts> team_rows(org::Tx& tx) {
	std::vector<nexus::TeamFacts> out;
	for (const auto& row : tx.query("SELECT id, settings_json FROM teams ORDER BY id")) {
		nexus::TeamFacts team{row.at("id").get<std::string>(), {}, row.at("settings_json").get<std::string>()};
		for (const auto& repo : tx.query("SELECT repo_origin FROM team_repos WHERE team_id = ? ORDER BY repo_origin", {team.id})) {
			team.origins.push_back(repo.at("repo_origin").get<std::string>());
		}
		out.push_back(std::move(team));
	}
	return out;
}

std::vector<nexus::DepartmentFacts> department_rows(org::Tx& tx) {
	std::vector<nexus::DepartmentFacts> out;
	if (!tx.has_table("use_cases")) return out;
	for (const auto& row : tx.query("SELECT d.id AS id, u.work_mode AS work_mode FROM departments d JOIN use_cases u ON u.id = d.use_case_id "
									"WHERE u.archived_at IS NULL ORDER BY d.id")) {
		out.push_back({row.at("id").get<std::string>(), row.at("work_mode").get<std::string>()});
	}
	return out;
}

} // namespace

GateFacts::GateFacts(GateFactsOptions options) : options_(std::move(options)),
	workflows_({[this] {
		if (!options_.repositories) throw std::runtime_error("Revisor is not configured");
		return workflow_rows(options_.repositories());
	}, options_.now_ms}) {}

nexus::GateFactSources GateFacts::collect() {
	nexus::GateFactSources out;
	for (const auto& row : options_.projects->list()) {
		out.projects.push_back({row.code, row.project, row.repo_origin, row.ddd_enabled, row.contract_enabled, row.tests_required, row.ontime_tests_required, row.conflux_flow});
	}
	if (options_.org) {
		options_.org->read([&](org::Tx& tx) {
			out.teams = team_rows(tx);
			out.departments = department_rows(tx);
			return 0;
		});
	}
	const auto stored = options_.tables->snapshot();
	const admin::AdminSettings settings(stored, *options_.env);
	out.main_push_allowlist = settings.main_push_allowlist();
	out.strong_impl_models = settings.strong_impl_models();
	//外のサービスを待つのは最後 (DB の鍵を持ったまま待たない)
	out.workflows = workflows_.read();
	return out;
}

std::optional<std::string> GateFacts::pr_status(const nexus::PrReference& reference) {
	if (!reference.github) return options_.local_pr_status ? options_.local_pr_status(reference.text) : std::nullopt;
	if (!options_.prs) return std::nullopt;
	const auto row = options_.prs->find_by_key(reference.github->origin, reference.github->number);
	return row ? std::optional(row->state) : std::nullopt;
}

void GateFacts::connect(http::RouteDeps& deps, std::function<void(const std::string&)> log) {
	auto& out = deps.gate_facts;
	out.sites = deps.nexus.sites;
	out.log = std::move(log);
	if (options_.projects && options_.tables && options_.env) out.facts = [this] { return collect(); };
	out.pr_status = [this](const nexus::PrReference& reference) { return pr_status(reference); };
}

} // namespace concordia::app
