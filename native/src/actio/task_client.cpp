// Domain: taskflow
// Cc のタスクの Actio での読み書きの芯 (TS 版 actio-task-client.ts の写し)。説明は task_client.hpp。
#include "actio/task_client.hpp"

#include "actio/failure.hpp"
#include "actio/task_pages.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <set>

namespace concordia::actio {

namespace {

using lapilli::Json;

std::optional<std::string> text_or_null(const Json& task, const char* key) {
	const auto found = task.find(key);
	if (found == task.end() || !found->is_string()) return std::nullopt;
	return found->get<std::string>();
}

std::string text(const Json& task, const char* key) { return text_or_null(task, key).value_or(""); }

std::string task_path(const std::string& id) { return "/api/tasks/" + lapilli::url::encode_uri_component(id); }

//範囲の外のタスクは止める (TS 版 scoped)
const Json& scoped(const Binding& binding, const Json& task) {
	if (text_or_null(task, "projectId") != binding.project_id || !task_owner_in_scope(binding, text_or_null(task, "ownerId"))
		|| !task_team_in_scope(binding, text_or_null(task, "teamId")) || text_or_null(task, "source") != kWorkflowSource
		|| text_or_null(task, "pluginId") != kWorkflowSource) {
		throw ActioError("Actio task ownership mismatch");
	}
	return task;
}

//チームを決めない一覧に混ざる、同じプロジェクトの他のチームのタスク (範囲の違反ではない)
bool other_team_task_of_teamless_listing(const Binding& binding, const Json& task) {
	const auto team = text_or_null(task, "teamId");
	return !binding.team_id && team && !task_team_in_scope(binding, team) && text_or_null(task, "projectId") == binding.project_id
		&& text(task, "ownerId") == binding.owner_id && text_or_null(task, "source") == kWorkflowSource
		&& text_or_null(task, "pluginId") == kWorkflowSource;
}

std::vector<Json> scope_list(const Binding& binding, std::vector<Json> tasks) {
	std::vector<Json> out;
	for (auto& task : tasks) {
		if (other_team_task_of_teamless_listing(binding, task)) continue;
		scoped(binding, task);
		out.push_back(std::move(task));
	}
	return out;
}

//サービスは自分のタスクを持たないので、見えるもの全部をチーム (team_id) で絞る
const char* list_scope(const Binding& binding) { return binding.service() ? "all" : "owned"; }

lapilli::url::QueryList list_query(const Binding& binding) {
	lapilli::url::QueryList query{{"scope", list_scope(binding)}, {"project", binding.project_id}, {"pluginId", kWorkflowSource}};
	if (binding.team_id && !binding.team_id->empty()) query_set(query, "team_id", *binding.team_id);
	return query;
}

bool nullable_string(const Json& value) { return value.is_null() || value.is_string(); }

void warn_to(const std::function<void(const std::string&)>& warn, const std::string& message) {
	if (warn) warn(message);
}

} // namespace

std::optional<std::string> overview_page_failure(int completed_pages, const std::string& code) {
	if (completed_pages > 0 && (code == "actio_read_timeout" || code == "actio_unreachable" || code == "actio_response_invalid")) return code;
	return std::nullopt;
}

std::optional<Json> parse_workflow_task(const Json& value) {
	static const std::set<std::string> statuses{"open", "in_progress", "blocked", "done", "cancelled"};
	if (!value.is_object()) return std::nullopt;
	Json out = Json::object();
	const auto required = [&](const char* key, auto check) {
		const auto found = value.find(key);
		if (found == value.end() || !check(*found)) return false;
		out[key] = *found;
		return true;
	};
	const auto optional = [&](const char* key, auto check) {
		const auto found = value.find(key);
		if (found == value.end()) return true;
		if (!check(*found)) return false;
		out[key] = *found;
		return true;
	};
	const auto string = [](const Json& v) { return v.is_string(); };
	const auto id = [](const Json& v) { return v.is_string() && !v.get<std::string>().empty(); };
	const auto status = [&](const Json& v) { return v.is_string() && statuses.contains(v.get<std::string>()); };
	const auto record = [](const Json& v) { return v.is_null() || v.is_object(); };
	const auto strings = [](const Json& v) {
		if (!v.is_array()) return false;
		for (const auto& item : v) {
			if (!item.is_string()) return false;
		}
		return true;
	};
	const auto boolean = [](const Json& v) { return v.is_boolean(); };
	const auto number = [](const Json& v) { return v.is_null() || v.is_number(); };
	if (!required("id", id) || !required("title", string) || !optional("description", nullable_string)
		|| !required("projectId", nullable_string) || !required("ownerId", string) || !required("teamId", nullable_string)
		|| !optional("assigneeId", nullable_string) || !required("status", status) || !required("source", nullable_string)
		|| !required("sourceRef", nullable_string) || !required("pluginId", nullable_string) || !required("pluginPayload", record)
		|| !required("createdAt", string) || !optional("updatedAt", string) || !optional("priority", nullable_string)
		|| !optional("category", nullable_string) || !optional("deadline", nullable_string) || !optional("blockedBy", strings)
		|| !optional("isCriticalPath", boolean) || !optional("slackDays", number) || !optional("criticalPathError", nullable_string)) {
		return std::nullopt;
	}
	return out;
}

std::string workflow_status(const std::string& remote) {
	if (remote == "open") return "pending";
	if (remote == "done" || remote == "cancelled") return remote;
	return "delegated";
}

std::string remote_status(const std::string& status) {
	if (status == "pending") return "open";
	if (status == "delegated") return "in_progress";
	return status;
}

SessionMetadata task_session_metadata(const Json& plugin_payload) {
	const auto session = [&](const char* key) -> std::optional<std::string> {
		if (!plugin_payload.is_object()) return std::nullopt;
		const auto found = plugin_payload.find(key);
		if (found == plugin_payload.end() || found->is_null()) return std::nullopt;
		if (!found->is_string() || lapilli::text::js_trim(found->get<std::string>()).empty()) {
			throw ActioError("Invalid Actio session metadata");
		}
		return found->get<std::string>();
	};
	SessionMetadata out;
	out.issued_by_session_id = session("issued_by_session_id");
	out.working_session_id = session("working_session_id");
	return out;
}

WorkflowClient::WorkflowClient(ActioRequest request, std::function<void(const std::string&)> warn)
	: request_(std::move(request)), warn_(std::move(warn)) {}

std::string WorkflowClient::source_identity(const Binding& binding, const std::string& source_ref) {
	Json identity = Json::array({binding.project_id, binding.owner_id,
		binding.team_id ? Json(*binding.team_id) : Json(nullptr), source_ref});
	return lapilli::crypto::sha256_hex(lapilli::json::stringify(identity));
}

Json WorkflowClient::decode(const Binding& binding, const Json& response) const {
	std::optional<Json> task;
	if (response.is_object()) {
		if (const auto found = response.find("task"); found != response.end()) task = parse_workflow_task(*found);
	}
	if (!task) throw ActioError("Invalid Actio task response");
	scoped(binding, *task);
	return std::move(*task);
}

std::vector<Json> WorkflowClient::list(const Binding& binding) {
	auto tasks = read_all_tasks([&](const std::string& path) { return request_(binding, "GET", path, std::nullopt); },
		list_query(binding), [](const Json& item) { return parse_workflow_task(item); });
	return scope_list(binding, std::move(tasks));
}

Json WorkflowClient::get(const Binding& binding, const std::string& id) {
	return bind_team_late(binding, decode(binding, request_(binding, "GET", task_path(id), std::nullopt)));
}

Json WorkflowClient::bind_team_late(const Binding& binding, const Json& task) {
	const auto team = late_bound_team(binding, text_or_null(task, "teamId"));
	if (!team || team->empty()) return task;
	const auto task_id = text(task, "id");
	try {
		Json patch = Json::object();
		patch["teamId"] = *team;
		//ローカルのチームのタスクには担当者が要る (create と同じ)
		if (binding.local() && text(task, "assigneeId").empty()) patch["assigneeId"] = binding.owner_id;
		auto bound = decode(binding, request_(binding, "PATCH", task_path(task_id), patch));
		if (text(bound, "id") != task_id || text_or_null(bound, "teamId") != team) throw ActioError("Actio late team binding not applied");
		return bound;
	} catch (const std::exception& e) {
		//タスクはもう範囲の中なので、書けなくても読み取りは止めない (次の 1 件の読み取りでまた試す)
		if (warn_) warn_("Actio late team binding failed; task used as team-less: reason=" + describe_failure(e.what()).code);
		return task;
	}
}

std::shared_ptr<std::mutex> WorkflowClient::metadata_lock(const Binding& binding, const std::string& id) {
	const auto key = lapilli::json::stringify(Json::array({binding.owner_id, binding.project_id,
		binding.team_id ? Json(*binding.team_id) : Json(nullptr), id}));
	std::lock_guard lock(locks_mutex_);
	std::erase_if(locks_, [](const auto& entry) { return entry.second.expired(); });
	if (auto existing = locks_[key].lock()) return existing;
	auto created = std::make_shared<std::mutex>();
	locks_[key] = created;
	return created;
}

CreateResult WorkflowClient::create(const Binding& binding, const CreateInput& input) {
	const auto source_ref = source_identity(binding, input.source_ref);
	const Json memory_links = input.memory_links;
	const auto verify_content = [&](const Json& task) {
		const auto& payload = task.at("pluginPayload");
		const bool payload_object = payload.is_object();
		const auto kind = payload_object ? payload.find("kind") : payload.end();
		const auto links = payload_object ? payload.find("memory_links") : payload.end();
		if (text(task, "title") != input.title || text(task, "description") != input.body
			|| !payload_object || kind == payload.end() || !kind->is_string() || kind->get<std::string>() != input.kind
			|| links == payload.end() || lapilli::json::stringify(*links) != lapilli::json::stringify(memory_links)) {
			throw ActioError("Actio task request identity reused with different content");
		}
	};
	std::optional<Json> listed;
	for (auto& task : list(binding)) {
		if (text_or_null(task, "sourceRef") == source_ref) {
			listed = std::move(task);
			break;
		}
	}
	if (listed) {
		//要約の一覧には本文が無い。比べる前・返す前に 1 件を読む
		Json existing = listed->contains("description") ? *listed
														: decode(binding, request_(binding, "GET", task_path(text(*listed, "id")), std::nullopt));
		if (!input.reuse_existing) verify_content(existing);
		return {std::move(existing), true};
	}
	Json payload = Json::object();
	payload["version"] = 3;
	payload["kind"] = input.kind;
	payload["memory_links"] = memory_links;
	payload["issued_by_session_id"] = input.issued_by_session_id ? Json(*input.issued_by_session_id) : Json(nullptr);
	payload["working_session_id"] = nullptr;
	if (input.template_name && !input.template_name->empty()) payload["template"] = *input.template_name;
	Json body = Json::object();
	body["title"] = input.title;
	body["description"] = input.body;
	body["projectId"] = binding.project_id;
	body["teamId"] = binding.team_id ? Json(*binding.team_id) : Json(nullptr);
	//ローカルの配置は確かめた持ち主が 1 人。チームのタスクには担当者が要る
	if (binding.team_id && !binding.team_id->empty() && binding.local()) body["assigneeId"] = binding.owner_id;
	body["source"] = kWorkflowSource;
	body["sourceRef"] = source_ref;
	body["pluginId"] = kWorkflowSource;
	body["pluginRef"] = source_ref;
	body["pluginPayload"] = payload;
	body["status"] = remote_status(input.status.value_or("pending"));
	body["creatorType"] = "ai";
	body["deadline"] = input.due_at ? Json(*input.due_at) : Json(nullptr);
	auto task = decode(binding, request_(binding, "POST", "/api/tasks", body));
	if (text_or_null(task, "sourceRef") != source_ref) throw ActioError("Actio source identity mismatch");
	verify_content(task);
	const auto sessions = task_session_metadata(task.at("pluginPayload"));
	if (sessions.issued_by_session_id != input.issued_by_session_id || sessions.working_session_id) {
		throw ActioError("Invalid Actio session metadata");
	}
	return {std::move(task), false};
}

Json WorkflowClient::set_status(const Binding& binding, const std::string& id, const std::string& status) {
	const auto lock = metadata_lock(binding, id);
	std::lock_guard guard(*lock);
	get(binding, id);
	Json patch = Json::object();
	patch["status"] = remote_status(status);
	auto updated = decode(binding, request_(binding, "PATCH", task_path(id), patch));
	if (text(updated, "id") != id) throw ActioError("Actio task identity mismatch");
	const auto remote = text(updated, "status");
	if ((status == "blocked" ? remote : workflow_status(remote)) != status) throw ActioError("Invalid Actio task response");
	return updated;
}

OverviewPages WorkflowClient::list_for_overview(const Binding& binding) {
	OverviewPages out;
	int completed = 0;
	try {
		for_each_task_page([&](const std::string& path) { return request_(binding, "GET", path, std::nullopt); }, list_query(binding),
			[](const Json& item) { return parse_workflow_task(item); },
			[&](std::vector<Json>&& tasks) {
				for (auto& task : tasks) out.tasks.push_back(std::move(task));
				++completed;
				return true;
			});
	} catch (const std::exception& error) {
		out.partial_reason = overview_page_failure(completed, describe_failure(error.what()).code);
		if (!out.partial_reason) throw;
	}
	out.tasks = scope_list(binding, std::move(out.tasks));
	return out;
}

std::vector<taskflow::TriageTask> WorkflowClient::list_for_triage(const Binding& binding, const std::function<void()>& check) {
	lapilli::url::QueryList query{{"scope", list_scope(binding)}, {"project", binding.project_id}, {"status", "open"}, {"include", "description"}};
	if (binding.team_id && !binding.team_id->empty()) query_set(query, "team_id", *binding.team_id);
	const auto rows = read_all_tasks(
		[&](const std::string& path) {
			if (check) check();
			return request_(binding, "GET", path, std::nullopt);
		},
		query, [](const Json& item) { return parse_workflow_task(item); });
	if (check) check();
	std::vector<taskflow::TriageTask> eligible;
	std::set<std::string> ids;
	for (const auto& task : rows) {
		if (!taskflow::is_triage_task_in_scope(binding, task) || text(task, "status") != "open") continue;
		eligible.push_back(taskflow::triage_task(task));
		ids.insert(eligible.back().id);
	}
	if (ids.size() != eligible.size()) throw ActioError("Actio triage listing changed during pagination");
	std::erase_if(eligible, [](const taskflow::TriageTask& task) { return task.working; });
	return eligible;
}

std::optional<taskflow::TriageTask> WorkflowClient::read_triaged_task(const Binding& binding, const std::string& id) {
	const auto response = request_(binding, "GET", task_path(id), std::nullopt);
	std::optional<Json> task;
	if (response.is_object()) {
		if (const auto found = response.find("task"); found != response.end()) task = parse_workflow_task(*found);
	}
	if (!task) throw ActioError("Invalid Actio task response");
	if (text(*task, "id") != id || !taskflow::is_triage_task_in_scope(binding, *task)) return std::nullopt;
	return taskflow::triage_task(*task);
}

std::string WorkflowClient::cancel_triaged_task(const Binding& binding, const taskflow::TriageCancellation& proposal, const std::string& marker) {
	const auto lock = metadata_lock(binding, proposal.task.id);
	std::lock_guard guard(*lock);
	const auto kept = proposal.keep ? read_triaged_task(binding, proposal.keep->id) : std::nullopt;
	const auto task = read_triaged_task(binding, proposal.task.id);
	if (!task || !taskflow::may_cancel(proposal, task, kept)) return "changed";
	const std::string description = task->body + "\n\n" + marker + "\n" + proposal.reason;
	try {
		Json patch = Json::object();
		patch["status"] = "cancelled";
		patch["description"] = description;
		request_(binding, "PATCH", task_path(task->id), patch);
	} catch (const std::exception&) {
		warn_to(warn_, "triage cancellation response unconfirmed; reading back: task_id=" + task->id);
	}
	const auto verified = read_triaged_task(binding, task->id);
	return verified && verified->status == "cancelled" && verified->body == description ? "cancelled" : "unknown";
}

std::string WorkflowClient::record_confirmation(const Binding& binding, const taskflow::TriageTarget& target,
	const taskflow::ConfirmationDecision& decision, const std::function<bool()>& owns_work) {
	const auto lock = metadata_lock(binding, target.id);
	std::lock_guard guard(*lock);
	const auto patch = taskflow::confirmation_patch(read_triaged_task(binding, target.id), target, decision);
	if (!patch) return "changed";
	if (!owns_work()) return "unknown";
	try {
		Json body = Json::object();
		body["status"] = patch->status;
		body["description"] = patch->description;
		request_(binding, "PATCH", task_path(target.id), body);
	} catch (const std::exception&) {
		warn_to(warn_, "confirmation response unconfirmed; reading back: task_id=" + target.id);
	}
	const auto verified = read_triaged_task(binding, target.id);
	if (!taskflow::confirmation_readback(verified, *patch)) return "unknown";
	return decision.action == taskflow::ConfirmationAction::confirmed ? "done" : "problem";
}

} // namespace concordia::actio
