// Domain: taskflow
// 棚卸しの 1 日分の読み取り (TS 版 triage-scan.ts の写し)。説明は scan.hpp。
#include "taskflow/scan.hpp"

#include <algorithm>
#include <future>
#include <iterator>
#include <map>

namespace concordia::taskflow {

using lapilli::Json;

namespace {

Json nullable(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

Json target_json(const TriageTarget& target) {
	Json out = Json::object();
	out["id"] = target.id;
	out["title"] = target.title;
	out["revision"] = target.revision;
	return out;
}

std::string text(const Json& object, const char* key) {
	const auto found = object.find(key);
	if (found == object.end() || !found->is_string()) throw std::invalid_argument(std::string("triage proposal: ") + key);
	return found->get<std::string>();
}

TriageTarget parse_target(const Json& value) {
	if (!value.is_object()) throw std::invalid_argument("triage proposal: target");
	return {text(value, "id"), text(value, "title"), text(value, "revision")};
}

struct Outcome {
	ProjectReport project;
	ConfirmationProject confirmation;
	std::vector<TriageProposal> drafts;
};

BudgetCheck deadline_check(std::chrono::milliseconds budget) {
	const auto deadline = std::chrono::steady_clock::now() + budget;
	return [deadline] {
		if (std::chrono::steady_clock::now() >= deadline) throw TriageTimeout();
	};
}

Outcome inspect(const ScanInput& input, const actio::Binding& binding) {
	Outcome out;
	out.project.project = binding.project;
	out.confirmation.name = binding.project;
	out.confirmation.binding_key = triage_binding_key(binding);
	std::vector<TriageProposal> drafts;	//未達・重複の順に最初に出た順
	try {
		const auto check = deadline_check(input.budget);
		const auto tasks = input.list(binding, check);
		check();
		for (const auto& entry : classify_triage_tasks(tasks, input.now_ms)) {
			out.project.entries.push_back({entry.task.id, entry.task.title, entry.category, entry.reason});
			//サービスとしての紐付けは書けない。押しても反映できない整理案と確認の行は作らず、分類だけを載せる
			if (binding.service()) continue;
			if (entry.category == TriageCategory::review) {
				out.confirmation.items.push_back({entry.task.id, entry.task.title, entry.task.revision, entry.task.prs});
			}
			if (entry.category != TriageCategory::unmet && entry.category != TriageCategory::duplicate) continue;
			const std::string label = category_label(entry.category);
			auto plan = std::find_if(drafts.begin(), drafts.end(), [&](const TriageProposal& p) { return p.label == label; });
			if (plan == drafts.end()) {
				drafts.push_back({input.new_id(), input.date, binding.project, triage_binding_key(binding), label, {}});
				plan = std::prev(drafts.end());
			}
			TriageCancellation item;
			item.task = target_of(entry.task);
			item.reason = entry.reason;
			if (entry.keep) item.keep = target_of(*entry.keep);
			plan->items.push_back(std::move(item));
		}
	} catch (const std::exception& error) {
		const std::string code = dynamic_cast<const TriageTimeout*>(&error) ? "timeout" : "unavailable";
		out.project.entries.clear();
		out.project.error = code;
		out.confirmation.items.clear();
		out.confirmation.error = code;
		return out;
	}
	out.drafts = std::move(drafts);
	return out;
}

} // namespace

std::string triage_binding_key(const actio::Binding& binding) {
	return lapilli::json::stringify(Json::array({binding.project_id, binding.owner_id, nullable(binding.team_id), nullable(binding.subsidiary_id)}));
}

Json proposal_json(const TriageProposal& proposal) {
	Json items = Json::array();
	for (const auto& item : proposal.items) {
		Json row = Json::object();
		row["task"] = target_json(item.task);
		row["reason"] = item.reason;
		if (item.keep) row["keep"] = target_json(*item.keep);
		items.push_back(std::move(row));
	}
	Json out = Json::object();
	out["id"] = proposal.id;
	out["date"] = proposal.date;
	out["project"] = proposal.project;
	out["bindingKey"] = proposal.binding_key;
	out["label"] = proposal.label;
	out["items"] = std::move(items);
	return out;
}

TriageProposal parse_proposal(const Json& value) {
	if (!value.is_object()) throw std::invalid_argument("triage proposal: not an object");
	TriageProposal out{text(value, "id"), text(value, "date"), text(value, "project"), text(value, "bindingKey"), text(value, "label"), {}};
	const auto items = value.find("items");
	if (items == value.end() || !items->is_array()) throw std::invalid_argument("triage proposal: items");
	for (const auto& row : *items) {
		if (!row.is_object()) throw std::invalid_argument("triage proposal: item");
		TriageCancellation item;
		item.task = parse_target(row.contains("task") ? row.at("task") : Json());
		item.reason = text(row, "reason");
		if (const auto keep = row.find("keep"); keep != row.end() && !keep->is_null()) item.keep = parse_target(*keep);
		out.items.push_back(std::move(item));
	}
	return out;
}

ScanResult scan_triage(const ScanInput& input) {
	ScanResult result;
	result.report.date = input.date;
	std::vector<actio::Binding> bindings;
	try {
		const auto check = deadline_check(input.budget);
		bindings = input.bindings();
		check();
	} catch (const std::exception&) {
		result.report.discovery_failed = true;
		return result;
	}
	for (std::size_t index = 0; index < bindings.size(); index += kProjectConcurrency) {
		std::vector<std::future<Outcome>> batch;
		for (std::size_t i = index; i < std::min(bindings.size(), index + kProjectConcurrency); ++i) {
			batch.push_back(std::async(std::launch::async, [&input, &binding = bindings[i]] { return inspect(input, binding); }));
		}
		for (auto& future : batch) {
			auto outcome = future.get();
			result.report.projects.push_back(std::move(outcome.project));
			result.confirmations.push_back(std::move(outcome.confirmation));
			for (auto& draft : outcome.drafts) result.proposals.push_back(std::move(draft));
		}
	}
	result.report.proposal_count = result.proposals.size();
	return result;
}

} // namespace concordia::taskflow
