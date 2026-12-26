// Domain: bug-bounty
#include "bounty/actio.hpp"

#include <lapilli/url.hpp>

namespace concordia::bounty {

namespace {

constexpr const char* kSource = "concordia.bounty.v1";
constexpr std::string_view kReference = "actio:";

struct Resolved {
	std::optional<actio::Binding> binding;
	ActioTask refused;
};

Resolved resolve(const ActioPorts& ports, const Json& report) {
	const auto project = org::text_of(report, "project_code").value_or("");
	const auto company = org::text_of(report, "subsidiary_id");
	const auto repo_path = ports.repo_path(project);
	if (!repo_path || repo_path->empty()) return {std::nullopt, {"", "no_binding", "project has no workspace"}};
	std::vector<actio::Binding> matches;
	try {
		matches = ports.bindings(actio::BindingScope::repo_path(*repo_path));
	} catch (const std::exception& error) {
		return {std::nullopt, {"", "actio_unavailable", error.what()}};
	}
	std::erase_if(matches, [&](const actio::Binding& binding) { return binding.project_id != project || binding.subsidiary_id != company; });
	if (matches.empty()) return {std::nullopt, {"", "no_binding", "no Actio binding for " + project}};
	if (matches.size() > 1) return {std::nullopt, {"", "team_ambiguous", "several Actio bindings match"}};
	const auto& binding = matches.front();
	//チームが 0 件か複数なら、どこに積むかを決められない
	if (!binding.team_id) return {std::nullopt, {"", "team_ambiguous", std::to_string(binding.team_candidates ? binding.team_candidates->size() : 0) + " teams registered"}};
	if (!binding.local()) return {std::nullopt, {"", "assignee_unresolved", "team default assignee is unknown"}};
	return {binding, {}};
}

//{task: {...}} か裸のタスクの欄
std::optional<std::string> task_field(const Json& body, const char* name) {
	if (!body.is_object()) return std::nullopt;
	return org::text_of(body.contains("task") ? body.at("task") : body, name);
}

} // namespace

ActioTask create_actio_task(const ActioPorts& ports, const Json& report, const std::string& title, const std::string& description) {
	const auto [binding, refused] = resolve(ports, report);
	if (!binding) return refused;
	const Json body{{"title", title}, {"description", description}, {"projectId", binding->project_id}, {"teamId", *binding->team_id}, {"assigneeId", binding->owner_id}, {"source", kSource},
		{"sourceRef", report.at("id")}, {"kind", "issue"}, {"lane", "backlog"}, {"executorType", "ai"}, {"creatorType", "ai"}, {"status", "open"}};
	try {
		const auto id = task_field(ports.request(*binding, "POST", "/api/tasks", body), "id").value_or("");
		if (id.empty()) return {"", "rejected", "Actio returned no task id"};
		return {std::string(kReference) + id, "", ""};
	} catch (const std::exception& error) {
		//4xx の断りは直らない。ほかは待ってやり直す
		const std::string message = error.what();
		return {"", message.find("rejected (4") != std::string::npos ? "rejected" : "actio_unavailable", message};
	}
}

std::optional<std::string> actio_task_status(const ActioPorts& ports, const Json& report) {
	const auto reference = org::text_of(report, "actio_task_ref").value_or("");
	if (!reference.starts_with(kReference)) return std::nullopt;
	const auto [binding, refused] = resolve(ports, report);
	if (!binding) return std::nullopt;
	try {
		return task_field(ports.request(*binding, "GET", "/api/tasks/" + lapilli::url::encode_uri_component(reference.substr(kReference.size())), std::nullopt), "status");
	} catch (const std::exception&) {
		return std::nullopt;
	}
}

} // namespace concordia::bounty
