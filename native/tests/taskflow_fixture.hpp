// Domain: taskflow
// P7c のテストの共通の道具: Node 版が書き出した期待値 (native/parity/fixtures/taskflow.json、native/parity/tools/taskflow.mjs) の
// 読み込み、randomUUID の ID を出てきた順の uuid-<n> に置き換える比べ方、期待値の形と C++ 版の型の行き来、
// 台本どおりに答える偽の Actio (TS 版の fakeActio と同じ答え方)。
#pragma once
#include "actio/acting_for.hpp"
#include "actio/failure.hpp"
#include "actio/task_client.hpp"
#include "taskflow/policy.hpp"
#include "taskflow/repository.hpp"
#include "taskflow/scan.hpp"

#include "actio_fixture.hpp"
#include "support/test_paths.hpp"

#include <lapilli/url.hpp>

#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace taskflow_fixture {

using lapilli::Json;
namespace actio = concordia::actio;
namespace taskflow = concordia::taskflow;
using actio_fixture::same;

inline const Json& fixture() {
	static const Json data = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/taskflow.json", std::ios::binary);
		const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		return lapilli::json::parse(text);
	}();
	return data;
}

//TS 版 normalizeIds: UUID を出てきた順 (鍵の順にたどる) に uuid-<n> へ
class Normalizer {
public:
	Json apply(const Json& value) {
		if (value.is_string()) return replace(value.get<std::string>());
		if (value.is_array()) {
			Json out = Json::array();
			for (const auto& item : value) out.push_back(apply(item));
			return out;
		}
		if (value.is_object()) {
			Json out = Json::object();
			for (const auto& [key, item] : value.items()) {
				const auto name = replace(key);
				out[name] = apply(item);
			}
			return out;
		}
		return value;
	}
	//uuid-<n> → 実際の ID (期待値の引数を C++ 版へ渡すとき)
	std::string actual(const std::string& normalized) const {
		for (const auto& [id, name] : names_) {
			if (name == normalized) return id;
		}
		return normalized;
	}

private:
	std::string replace(const std::string& text) {
		static const std::regex uuid("[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");
		std::string out;
		auto begin = std::sregex_iterator(text.begin(), text.end(), uuid);
		std::size_t last = 0;
		for (auto it = begin; it != std::sregex_iterator(); ++it) {
			out += text.substr(last, static_cast<std::size_t>(it->position()) - last);
			const auto id = it->str();
			auto found = names_.find(id);
			if (found == names_.end()) found = names_.emplace(id, "uuid-" + std::to_string(names_.size() + 1)).first;
			out += found->second;
			last = static_cast<std::size_t>(it->position() + it->length());
		}
		return out + text.substr(last);
	}
	std::map<std::string, std::string> names_;
};

inline std::optional<std::string> opt(const Json& object, const char* key) {
	const auto found = object.find(key);
	return found != object.end() && found->is_string() ? std::optional<std::string>(found->get<std::string>()) : std::nullopt;
}

inline Json nullable(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

inline taskflow::TriageTask task_of(const Json& value) {
	taskflow::TriageTask task;
	task.id = value.at("id").get<std::string>();
	task.title = value.at("title").get<std::string>();
	task.body = value.at("body").get<std::string>();
	task.revision = value.at("revision").get<std::string>();
	task.team = opt(value, "team");
	task.source = opt(value, "source");
	task.status = value.at("status").get<std::string>();
	task.working = value.at("working").get<bool>();
	task.created_at = value.at("createdAt").get<std::string>();
	task.last_changed = value.at("lastChanged").get<std::string>();
	task.prs = value.at("prs").get<std::vector<std::string>>();
	return task;
}

inline std::optional<taskflow::TriageTask> opt_task(const Json& value) {
	return value.is_null() ? std::nullopt : std::optional<taskflow::TriageTask>(task_of(value));
}

inline Json task_json(const taskflow::TriageTask& task) {
	return Json{{"id", task.id}, {"title", task.title}, {"body", task.body}, {"source", nullable(task.source)}, {"team", nullable(task.team)},
		{"status", task.status}, {"createdAt", task.created_at}, {"lastChanged", task.last_changed}, {"working", task.working},
		{"revision", task.revision}, {"prs", task.prs}};
}

inline taskflow::TriageTarget target_of(const Json& value) {
	return {value.at("id").get<std::string>(), value.value("title", std::string()), value.value("revision", std::string())};
}

inline taskflow::TriageCancellation cancellation_of(const Json& value) {
	taskflow::TriageCancellation proposal;
	proposal.task = target_of(value.at("task"));
	if (const auto keep = value.find("keep"); keep != value.end() && keep->is_object()) proposal.keep = target_of(*keep);
	proposal.reason = value.at("reason").get<std::string>();
	return proposal;
}

inline taskflow::ConfirmationDecision decision_of(const Json& value) {
	taskflow::ConfirmationDecision decision;
	decision.id = value.at("id").get<std::string>();
	decision.action = value.at("action") == "problem" ? taskflow::ConfirmationAction::problem : taskflow::ConfirmationAction::confirmed;
	decision.note = value.at("note").get<std::string>();
	decision.actor = value.at("actor").get<std::string>();
	decision.at = value.at("at").get<std::int64_t>();
	return decision;
}

inline taskflow::ConfirmationSelection selection_of(const Json& value) {
	taskflow::ConfirmationSelection selection;
	selection.task_id = value.at("taskId").get<std::string>();
	selection.revision = value.at("revision").get<std::string>();
	selection.action = value.at("action") == "problem" ? taskflow::ConfirmationAction::problem : taskflow::ConfirmationAction::confirmed;
	selection.note = value.at("note").get<std::string>();
	return selection;
}

inline std::vector<taskflow::ConfirmationProject> confirmations_of(const Json& value) {
	std::vector<taskflow::ConfirmationProject> out;
	for (const auto& item : value) {
		taskflow::ConfirmationProject project;
		project.name = item.at("name").get<std::string>();
		project.binding_key = item.at("bindingKey").get<std::string>();
		project.error = opt(item, "error");
		for (const auto& row : item.at("items")) {
			project.items.push_back({row.at("id").get<std::string>(), row.at("title").get<std::string>(), row.at("revision").get<std::string>(),
				row.at("prs").get<std::vector<std::string>>()});
		}
		out.push_back(std::move(project));
	}
	return out;
}

inline Json confirmations_json(const std::vector<taskflow::ConfirmationProject>& projects) {
	Json out = Json::array();
	for (const auto& project : projects) {
		Json items = Json::array();
		for (const auto& item : project.items) {
			items.push_back({{"id", item.id}, {"title", item.title}, {"revision", item.revision}, {"prs", item.prs}});
		}
		Json row = {{"name", project.name}, {"bindingKey", project.binding_key}, {"items", items}};
		if (project.error) row["error"] = *project.error;
		out.push_back(std::move(row));
	}
	return out;
}

inline Json stored_json(const taskflow::StoredProposal& stored) {
	return Json{{"plan", taskflow::proposal_json(stored.plan)}, {"decision", stored.decision}, {"actor", nullable(stored.actor)},
		{"cardClaimed", stored.card_claimed}, {"resultClaimed", stored.result_claimed}, {"results", stored.results}};
}

inline Json stored_list_json(const std::vector<taskflow::StoredProposal>& list) {
	Json out = Json::array();
	for (const auto& stored : list) out.push_back(stored_json(stored));
	return out;
}

inline Json checksheet_projects_json(const std::vector<taskflow::ChecksheetProject>& projects) {
	Json out = Json::array();
	for (const auto& p : projects) {
		out.push_back({{"id", p.id}, {"name", p.name}, {"error", nullable(p.error)}, {"total", p.total}, {"unknown", p.unknown}, {"queued", p.queued}});
	}
	return out;
}

inline Json checksheet_items_json(const std::optional<std::vector<taskflow::ChecksheetItem>>& items) {
	if (!items) return nullptr;
	Json out = Json::array();
	for (const auto& item : *items) {
		out.push_back({{"taskId", item.task_id}, {"title", item.title}, {"revision", item.revision}, {"prs", item.prs},
			{"outcome", nullable(item.outcome)}, {"decisionId", nullable(item.decision_id)}, {"action", nullable(item.action)},
			{"note", nullable(item.note)}, {"actor", nullable(item.actor)}, {"at", item.at ? Json(*item.at) : Json(nullptr)}});
	}
	return out;
}

inline Json jobs_json(const std::vector<taskflow::ConfirmationJob>& jobs) {
	Json out = Json::array();
	for (const auto& job : jobs) {
		out.push_back({{"id", job.id}, {"action", taskflow::confirmation_action_name(job.action)}, {"note", job.note}, {"actor", job.actor},
			{"at", job.at}, {"taskId", job.task_id}, {"title", job.title}, {"revision", job.revision}, {"bindingKey", job.binding_key}});
	}
	return out;
}

//TS 版 fakeActio: 一覧 (project と status で絞る)・1 件・PATCH (本文を重ねて updatedAt を変える)。送った要求を覚える。Thread-safety: thread-safe (mutex_ が守る)
class FakeActio {
public:
	explicit FakeActio(const Json& tasks, std::set<std::string> fail_patch = {}, std::string updated_at = "2026-12-14T01:00:00.000Z")
		: fail_patch_(std::move(fail_patch)), updated_at_(std::move(updated_at)) {
		for (const auto& task : tasks) {
			order_.push_back(task.at("id").get<std::string>());
			store_[order_.back()] = task;
		}
	}

	actio::ActioRequest request() {
		return [this](const actio::Binding& binding, const std::string& method, const std::string& path, const std::optional<Json>& body) {
			return handle(binding, method, path, body);
		};
	}

	Json requests() {
		const std::lock_guard lock(mutex_);
		return requests_;
	}
	Json store() {
		const std::lock_guard lock(mutex_);
		Json out = Json::array();
		for (const auto& id : order_) out.push_back(store_.at(id));
		return out;
	}

private:
	Json handle(const actio::Binding& binding, const std::string& method, const std::string& path, const std::optional<Json>& body) {
		const std::lock_guard lock(mutex_);
		std::optional<std::string> acting;
		for (const auto& [name, value] : actio::acting_for_headers()) {
			if (name == actio::kActingForHeader) acting = value;
		}
		requests_.push_back({{"method", method}, {"path", path}, {"body", body ? *body : Json(nullptr)}, {"actingFor", nullable(acting)},
			{"project", binding.project_id}});
		const auto mark = path.find('?');
		const std::string pathname = path.substr(0, mark);
		const auto query = lapilli::url::parse_query(mark == std::string::npos ? std::string() : path.substr(mark + 1));
		if (method == "GET" && pathname == "/api/tasks") {
			const auto project = lapilli::url::query_get(query, "project");
			const auto status = lapilli::url::query_get(query, "status");
			Json listed = Json::array();
			for (const auto& id : order_) {
				const auto& task = store_.at(id);
				if (opt(task, "projectId") != project) continue;
				if (status && !status->empty() && task.at("status") != *status) continue;
				listed.push_back(task);
			}
			return Json{{"tasks", listed}};
		}
		const auto raw = pathname.substr(std::string("/api/tasks/").size());
		const auto id = lapilli::url::decode_uri_component(raw).value_or(raw);
		const auto found = store_.find(id);
		if (found == store_.end()) throw actio::ActioError("Actio task request rejected (404)");
		if (method == "PATCH") {
			for (const auto& [key, value] : body->items()) found->second[key] = value;
			found->second["updatedAt"] = updated_at_;
			if (fail_patch_.contains(id)) throw actio::ActioError(actio::kOutcomeUnknown);
		}
		return Json{{"task", found->second}};
	}

	std::mutex mutex_;
	std::vector<std::string> order_;
	std::map<std::string, Json> store_;
	Json requests_ = Json::array();
	std::set<std::string> fail_patch_;
	std::string updated_at_;
};

} // namespace taskflow_fixture
