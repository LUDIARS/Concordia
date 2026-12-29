// Domain: workflow-loops
// @spec ワークフローのループの見える化 / 4. 読み手
#include "loops/path_counts.hpp"

#include "loops/definitions.hpp"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::loops {

using org::Json;

namespace {

constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;

struct Outside {
	std::string label;
	bool waiting = false;	//人か次の手を待っている物。古くても数える
};
using Outsides = std::map<std::string, Outside, std::less<>>;

struct Source {
	std::string workflow;
	const char* table;
	//state・changed_at (ミリ秒) の 2 列を返す SELECT
	const char* rows;
	Outsides asides;	//段の並びから外れた状態。ここにも無い状態は「そのほか」
};

const std::vector<Source>& sources() {
	static const std::vector<Source> kSources = {
		//配られた物は、精査と作業のどちらの段かで分ける
		{std::string(id::kTask), "federation_tasks",
			"SELECT CASE state WHEN 'leased' THEN COALESCE(json_extract(task_json, '$.stage'), 'review') ELSE state END AS state, updated_at AS changed_at FROM federation_tasks",
			{{"needs-human", {"人へ回した", true}}, {"failed", {"失敗"}}, {"rejected", {"精査で断った"}}}},
		{std::string(id::kIssue), "github_issue_runs", "SELECT status AS state, updated_at AS changed_at FROM github_issue_runs", {{"failed", {"失敗"}}, {"skipped", {"見送り"}}}},
		{std::string(id::kBounty), "bounty_reports", "SELECT status AS state, updated_at AS changed_at FROM bounty_reports", {{"rejected", {"見送り"}}, {"duplicate", {"重複"}}, {"withdrawn", {"取り下げ"}}}},
		{std::string(id::kDesk), "desk_requests", "SELECT state, updated_at AS changed_at FROM desk_requests", {{"launch_failed", {"起動の失敗", true}}}},
		{std::string(id::kProposal), "launch_proposals", "SELECT state, updated_at AS changed_at FROM launch_proposals", {{"launch_failed", {"起動の失敗", true}}, {"dismissed", {"見送り"}}, {"expired", {"期限切れ"}}}},
		{std::string(id::kConfirm), "confirm_runs", "SELECT status AS state, updated_at AS changed_at FROM confirm_runs", {{"failed", {"失敗"}}, {"rejected", {"だめ"}}}},
		//案件 1 つを、いちばん進んでいる工程の状態で数える
		{std::string(id::kDirector), "director_steps",
			"SELECT CASE WHEN SUM(status='blocked')>0 THEN 'blocked' WHEN SUM(status='active')>0 THEN 'active' WHEN SUM(status NOT IN ('completed','cancelled'))>0 THEN 'pending' "
			"ELSE 'completed' END AS state, MAX(updated_at) AS changed_at FROM director_steps GROUP BY case_id", {}},
	};
	return kSources;
}

struct Row {
	std::string state;
	std::int64_t changed_at = 0;
};

//記事は「開いている間に済んだ段」から今の段を決める
std::vector<Row> knowledge_rows(org::Tx& tx, std::int64_t now_ms) {
	std::vector<Row> out;
	const bool staged = tx.has_table("knowledge_flow_stages");
	for (const auto& row : tx.query("SELECT a.id AS id, a.state AS state, COALESCE(j.attempts, 0) AS attempts, COALESCE(j.generation, 0) AS generation FROM knowledge_flow_articles a "
									"LEFT JOIN knowledge_flow_jobs j ON j.article_id=a.id", {}, {"id", "attempts", "generation"})) {
		auto state = row.at("state").get<std::string>();
		if (state == "open" && row.at("attempts").get<std::int64_t>() >= 4) {
			state = "held";
		} else if (state == "open") {
			const auto done = staged ? tx.query("SELECT stage FROM knowledge_flow_stages WHERE article_id=? AND generation=?", {row.at("id"), row.at("generation")}) : std::vector<Json>{};
			const auto research = std::ranges::count_if(done, [](const Json& stage) { return stage.at("stage").get<std::string>().starts_with("research-"); });
			state = done.empty() ? "fetch" : research < 2 ? "evidence" : "evaluate";
		}
		out.push_back({std::move(state), now_ms});	//記事の表は終わった時刻を持たないので、済みは全部を数える
	}
	return out;
}

Counts tally(const Workflow& workflow, const std::vector<Row>& rows, const Outsides& names, std::int64_t now_ms) {
	const auto recent = now_ms - kFinishedDays * kDayMs;
	Counts out{std::vector<std::int64_t>(workflow.steps.size(), 0), {}};
	std::map<std::string, std::int64_t> asides;
	for (const auto& row : rows) {
		const auto position = workflow.position(row.state);
		const auto name = names.find(row.state);
		const bool waiting = position ? *position + 1 < workflow.steps.size() : name != names.end() && name->second.waiting;
		if (!waiting && row.changed_at < recent) continue;
		if (position) {
			++out.steps[*position];
			continue;
		}
		++asides[name == names.end() ? "そのほか" : std::string(name->second.label)];
	}
	for (auto& [label, count] : asides) out.asides.push_back({label, count});
	return out;
}

} // namespace

std::optional<Counts> count_path(org::Tx& tx, std::string_view workflow, std::int64_t now_ms) {
	const auto* definition = find_workflow(workflow);
	if (definition != nullptr && workflow == id::kKnowledge) {
		if (!tx.has_table("knowledge_flow_articles") || !tx.has_table("knowledge_flow_jobs")) return std::nullopt;
		return tally(*definition, knowledge_rows(tx, now_ms), {{"held", {"保留", true}}}, now_ms);
	}
	const auto source = std::ranges::find(sources(), workflow, &Source::workflow);
	if (definition == nullptr || source == sources().end()) throw std::invalid_argument("not a path: " + std::string(workflow));
	if (!tx.has_table(source->table)) return std::nullopt;
	std::vector<Row> rows;
	for (const auto& row : tx.query(source->rows, {}, {"changed_at"})) rows.push_back({row.at("state").get<std::string>(), row.at("changed_at").get<std::int64_t>()});
	return tally(*definition, rows, source->asides, now_ms);
}

} // namespace concordia::loops
