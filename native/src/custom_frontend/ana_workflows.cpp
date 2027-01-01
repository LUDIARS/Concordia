// Domain: custom-frontend
#include "custom_frontend/ana_workflows.hpp"

#include "ana/surface/workflow_routes.hpp"

#include <string_view>
#include <vector>

namespace concordia::custom_frontend {

namespace {

Answer told(const ana::surface::Outcome& outcome) {
	if (outcome) return {200, *outcome};
	auto out = refused(outcome.error().status, outcome.error().error, outcome.error().message);
	if (outcome.error().problems.empty()) return out;
	out.body["problems"] = Json::array();
	for (const auto& problem : outcome.error().problems) out.body["problems"].push_back({{"path", problem.path}, {"message", problem.message}});
	return out;
}

} // namespace

WorkflowPort ana_workflows(ana::surface::Runtime& runtime) {
	//資格は、Cernere でログインした本人の画面からだけ出る。役割は設定の roles が決める
	const auto person = [](const std::string& user) { return ana::Person{user, true}; };
	const auto run = [&runtime, person](const std::string& user, const std::vector<std::string_view>& path, const Json& draft) {
		const auto operation = ana::surface::workflow_operation(runtime, path);
		return operation ? told(operation(runtime, person(user), draft)) : refused(503, "workflows_not_open");
	};
	WorkflowPort out;
	out.read = [&runtime, person](const std::string& user, const std::string& uid, const std::string& project) {
		std::vector<std::string_view> path{"workflows"};
		if (!uid.empty()) path.emplace_back(uid);
		const auto answer = ana::surface::read_workflows(runtime, person(user), path, project.empty() ? std::nullopt : std::optional(project));
		return answer ? told(*answer) : refused(503, "workflows_not_open");
	};
	out.check = [run](const std::string& user, const Json& draft) { return run(user, {"workflows", "check"}, draft); };
	out.save = [run](const std::string& user, const Json& draft) { return run(user, {"workflows"}, draft); };
	return out;
}

} // namespace concordia::custom_frontend
