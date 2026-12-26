// Domain: auto-loop
#include "auto_loop/actio_source.hpp"

#include "actio/failure.hpp"
#include "auto_loop/loop.hpp"

#include <stdexcept>

namespace concordia::auto_loop {

namespace {

constexpr std::string_view kReference = "actio:";

Candidate candidate(const std::string& project, const Json& task, const Labels& claimed) {
	Candidate out;
	out.project = project;
	out.reference = std::string(kReference) + org::text_of(task, "id").value_or("");
	out.title = org::text_of(task, "title").value_or("");
	out.status = actio::workflow_status(org::text_of(task, "status").value_or(""));
	out.priority = org::text_of(task, "priority");
	out.created_at = org::text_of(task, "createdAt").value_or("");
	out.category = org::text_of(task, "category");
	out.assigned = actio::task_session_metadata(task.at("pluginPayload")).working_session_id.has_value() || claimed.contains(out.reference);
	return out;
}

} // namespace

std::vector<std::string> ActioSource::linked_projects() {
	Labels paths;
	for (const auto& binding : bindings_(std::nullopt)) {
		if (!binding.subsidiary_id) paths.insert(actio::repository_key(binding.repo_path));
	}
	std::vector<std::string> out;
	for (const auto& row : projects_->list()) {
		if (paths.contains(actio::repository_key(row.repo_path))) out.push_back(row.code);
	}
	return out;
}

actio::Binding ActioSource::binding(const std::string& project) const {
	const auto row = projects_->find_by_code(project);
	if (!row) throw MissingTask("project " + project + " is not registered");
	const auto scope = actio::BindingScope::repo_path(row->repo_path);
	std::vector<actio::Binding> matches;
	for (const auto& binding : bindings_(scope)) {
		if (actio::matches_scope(binding.project, binding.repo_path, scope) && !binding.subsidiary_id) matches.push_back(binding);
	}
	if (matches.empty()) throw MissingTask("project " + project + " is not linked to Actio");
	if (matches.size() != 1) throw std::runtime_error("Actio task project binding missing or ambiguous");
	return matches.front();
}

std::vector<Candidate> ActioSource::list(const std::string& project) {
	const auto claimed = claimed_();
	std::vector<Candidate> out;
	for (const auto& task : client_.list(binding(project))) out.push_back(candidate(project, task, claimed));
	return out;
}

TaskDetail ActioSource::read(const std::string& project, const std::string& reference) {
	if (!reference.starts_with(kReference)) throw std::runtime_error("not an Actio reference");
	const auto target = binding(project);
	const auto task = [&] {
		try {
			return client_.get(target, reference.substr(kReference.size()));
		} catch (const actio::ActioError& error) {
			//消された・ほかのプロジェクトへ移された
			if (error.what() == actio::rejected_message(404) || error.what() == std::string("Actio task ownership mismatch")) throw MissingTask(error.what());
			throw;
		}
	}();
	TaskDetail out;
	static_cast<Candidate&>(out) = candidate(project, task, claimed_());
	out.body = org::text_of(task, "description").value_or("");
	return out;
}

std::vector<Candidate> ActioSource::list_all() {
	std::vector<Candidate> out;
	for (const auto& project : linked_projects()) {
		for (auto& task : list(project)) out.push_back(std::move(task));
	}
	return out;
}

std::vector<std::string> ActioSource::categories() {
	const auto body = request_(actio::local_access(), "GET", "/api/tasks/categories", std::nullopt);
	const auto items = body.is_object() && body.contains("items") ? body.at("items") : Json();
	const auto invalid = [] { return std::runtime_error("Invalid Actio category list response"); };
	if (!items.is_array()) throw invalid();
	std::vector<std::string> out;
	for (const auto& item : items) {
		if (!item.is_string() || item.get<std::string>().empty()) throw invalid();
		out.push_back(item.get<std::string>());
	}
	return out;
}

} // namespace concordia::auto_loop
