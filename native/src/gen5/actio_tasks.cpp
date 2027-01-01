// Domain: gen5-flow
// Gen5 の Actio の口 (TS 版 actio-tasks.ts・actio-task-writer.ts の写し)。説明は actio_tasks.hpp。
#include "gen5/actio_tasks.hpp"

#include "actio/task_pages.hpp"

#include <lapilli/text.hpp>

#include <regex>

namespace concordia::gen5 {

namespace {

using lapilli::Json;

const char* const kMissing = "このプロジェクトの Actio の紐付けがありません";
const char* const kAmbiguous = "このプロジェクトの Actio の紐付けが 1 つに決まりません";
const char* const kRegistrationUnreadable = "Actio のプロジェクト登録を読めませんでした";

std::optional<std::string> nullable_text(const Json& task, const char* key) {
	const auto found = task.find(key);
	if (found == task.end() || !found->is_string()) return std::nullopt;	//zod の .catch(null)
	return found->get<std::string>();
}

//zod の TaskSchema (id は 1 文字以上、title・status は文字列、ほかは文字列か null)
std::optional<Json> gen5_task_item(const Json& item) {
	if (!item.is_object()) return std::nullopt;
	const auto id = item.find("id");
	const auto title = item.find("title");
	const auto status = item.find("status");
	if (id == item.end() || !id->is_string() || id->get<std::string>().empty() || title == item.end() || !title->is_string()
		|| status == item.end() || !status->is_string()) {
		return std::nullopt;
	}
	return item;
}

} // namespace

actio::Binding select_actio_binding(const std::vector<actio::Binding>& candidates, const std::string& project_code) {
	if (candidates.empty()) throw SourceFailure(SourceErrorCode::ActioBindingMissing, kMissing);
	if (candidates.size() == 1) return candidates.front();
	std::vector<const actio::Binding*> exact;
	for (const auto& binding : candidates) {
		if (binding.project_id == project_code) exact.push_back(&binding);
	}
	if (exact.size() == 1) return *exact.front();
	throw SourceFailure(SourceErrorCode::ActioBindingAmbiguous, kAmbiguous);
}

lapilli::url::QueryList actio_task_query(const actio::Binding& binding) {
	lapilli::url::QueryList query{{"scope", "all"}, {"project", binding.project_id}, {"status", kActioOpenStatuses}};
	if (binding.team_id && !binding.team_id->empty()) actio::query_set(query, "team_id", *binding.team_id);
	return query;
}

ActioGen5Tasks::ActioGen5Tasks(actio::ActioRequest request, ActioBindings bindings, int max_pages)
	: request_(std::move(request)), bindings_(std::move(bindings)), max_pages_(max_pages) {}

ActioTasks ActioGen5Tasks::open_tasks(const std::string& project_code, const std::string& project_name) const {
	std::vector<actio::Binding> candidates;
	try {
		candidates = bindings_(actio::BindingScope::project(project_name));
	} catch (const std::exception& e) {
		//登録が 1 つに決まらないとき、読み手は "... ambiguous" / "Duplicate ..." を投げる
		const auto message = lapilli::text::ascii_lower(e.what());
		if (message.find("ambiguous") != std::string::npos || message.find("duplicate") != std::string::npos) {
			throw SourceFailure(SourceErrorCode::ActioBindingAmbiguous, kAmbiguous);
		}
		throw SourceFailure(SourceErrorCode::ActioUnavailable, kRegistrationUnreadable);
	}
	const auto binding = select_actio_binding(candidates, project_code);
	ActioTasks out;
	int pages = 0;
	try {
		actio::for_each_task_page([&](const std::string& path) { return request_(binding, "GET", path, std::nullopt); },
			actio_task_query(binding), gen5_task_item, [&](std::vector<Json>&& tasks) {
				if (pages >= max_pages_) {
					out.truncated = true;
					return false;
				}
				++pages;
				for (const auto& task : tasks) {
					out.tasks.push_back(ActioTask{task.at("id").get<std::string>(), task.at("title").get<std::string>(),
						task.at("status").get<std::string>(), nullable_text(task, "executorType"), nullable_text(task, "sprintId"),
						nullable_text(task, "updatedAt")});
				}
				return true;
			});
	} catch (const std::exception&) {
		throw SourceFailure(SourceErrorCode::ActioUnavailable, "Actio からタスクを読めませんでした");
	}
	return out;
}

ActioGen5TaskWriter::ActioGen5TaskWriter(actio::ActioRequest request, ActioBindings bindings)
	: request_(std::move(request)), bindings_(std::move(bindings)) {}

ActioTaskResult ActioGen5TaskWriter::create(const EnabledProject& project, const ActioTaskInput& input) {
	ActioTaskResult result;
	actio::Binding binding;
	try {
		binding = select_actio_binding(bindings_(actio::BindingScope::project(project.name)), project.code);
	} catch (const SourceFailure& failure) {
		result.reason = failure.what();
		return result;
	} catch (const std::exception&) {
		result.retryable = true;
		result.reason = kRegistrationUnreadable;
		return result;
	}
	if (binding.service()) {
		//公開モードの Actio はサービスの書き込みを受けない。待っても変わらないので繰り返さない
		result.reason = "この Actio の紐付けは読み取りだけです";
		return result;
	}
	std::optional<std::string> assignee = project.config.actio_assignee;
	if (!assignee && binding.team_id && !binding.team_id->empty() && binding.local()) assignee = binding.owner_id;
	Json body = Json::object();
	body["title"] = input.title;
	body["description"] = input.description;
	body["projectId"] = binding.project_id;
	body["teamId"] = binding.team_id ? Json(*binding.team_id) : Json(nullptr);
	if (assignee && !assignee->empty()) body["assigneeId"] = *assignee;
	body["source"] = kGen5ActioSource;
	body["sourceRef"] = input.source_ref;
	body["executorType"] = "ai";
	body["creatorType"] = "ai";
	body["status"] = "open";
	try {
		const auto response = request_(binding, "POST", "/api/tasks", body);
		std::optional<std::string> id;
		if (response.is_object()) {
			const auto task_it = response.find("task");
			const Json& task = task_it != response.end() ? *task_it : response;
			if (task.is_object()) {
				const auto found = task.find("id");
				if (found != task.end() && found->is_string() && !found->get<std::string>().empty()) id = found->get<std::string>();
			}
		}
		if (!id) {
			result.reason = "Actio がタスク ID を返しませんでした";
			return result;
		}
		result.ok = true;
		result.task_id = *id;
		return result;
	} catch (const std::exception& e) {
		//4xx は内容の問題なので繰り返さない。それ以外 (届かない・5xx) は再試行する
		static const std::regex rejected(R"(rejected \((4\d\d)\))");
		if (std::regex_search(e.what(), rejected)) {
			result.reason = "Actio がタスクを受け付けませんでした";
			return result;
		}
		result.retryable = true;
		result.reason = "Actio に届きませんでした";
		return result;
	}
}

} // namespace concordia::gen5
