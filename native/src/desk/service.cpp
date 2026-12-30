// Domain: request-desk
#include "desk/service.hpp"

#include <algorithm>

namespace concordia::desk {

namespace {

std::string ascii_lower(std::string text) {
	for (auto& c : text) {
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	}
	return text;
}

} // namespace

const char* submit_kind_name(SubmitDeskOutcome::Kind kind) {
	switch (kind) {
	case SubmitDeskOutcome::Kind::created: return "created";
	case SubmitDeskOutcome::Kind::existing: return "existing";
	case SubmitDeskOutcome::Kind::conflict: return "conflict";
	case SubmitDeskOutcome::Kind::invalid: return "invalid";
	case SubmitDeskOutcome::Kind::disabled: return "disabled";
	}
	return "invalid";
}

DeskService::DeskService(DeskRepository& repo, DeskServicePorts ports) : repo_(repo), ports_(std::move(ports)) {}

SubmitDeskOutcome DeskService::submit(const SubmitDeskInput& input) {
	using Kind = SubmitDeskOutcome::Kind;
	const auto origin = origin_of_request_key(input.request_key);
	if (!origin) return {Kind::invalid, std::nullopt, "受付キーの形が違います"};
	if (auto problem = desk_body_problem(input.body)) return {Kind::invalid, std::nullopt, *problem};
	auto requester = js_slice(js_trim_all(input.requester), kDeskRequesterMaxChars);
	if (requester.empty()) requester = "unknown";
	//同じキーの同時の受付は一意制約で負けた側が読み直す
	for (int attempt = 0; attempt < 2; ++attempt) {
		const auto existing = repo_.find_by_key(input.request_key);
		const auto decision = decide_submission(existing ? &*existing : nullptr, input.body, input.provider, input.project);
		//受付済みの再送は OFF 後でも既存を返す (結果不明の照合を止めない)
		if (decision == SubmitDecision::existing) return {Kind::existing, existing, {}};
		if (decision == SubmitDecision::conflict) return {Kind::conflict, existing, {}};
		if (!enabled()) return {Kind::disabled, std::nullopt, {}};
		NewDeskRequest row;
		row.id = ports_.id();
		row.request_key = input.request_key;
		row.origin = *origin;
		row.requester = requester;
		row.provider = input.provider;
		row.body = js_trim_all(input.body);
		//C++ 版は常に振り分ける (TS 版は projects の口があるとき 1)
		row.routing_enabled = 1;
		row.requested_project = normalize_requested_project(input.project);
		row.requester_trusted = input.trusted;
		try {
			return {Kind::created, repo_.insert(row, ports_.now()), {}};
		} catch (const lapilli::sqlite::Error& error) {
			if (error.code() != 19 || attempt > 0) throw;	//SQLITE_CONSTRAINT
		}
	}
	return {Kind::invalid, std::nullopt, "受付キーの形が違います"};
}

std::vector<DeskProject> DeskService::projects() const {
	std::vector<DeskProject> out;
	if (!ports_.projects) return out;
	for (const auto& project : ports_.projects()) out.push_back(DeskProject{project.code, project.name, {}});
	return out;
}

std::optional<DeskProject> DeskService::project(const std::string& code) const {
	if (!ports_.projects) return std::nullopt;
	const auto wanted = ascii_lower(js_trim_all(code));
	for (const auto& project : ports_.projects()) {
		if (ascii_lower(project.code) == wanted) return project;
	}
	return std::nullopt;
}

std::optional<DeskRequest> DeskService::select_project(const std::string& id, const std::string& code) {
	const auto chosen = project(code);
	if (!chosen) return std::nullopt;
	const auto request = repo_.find(id);
	if (!request || request->routing_issue != "project") return std::nullopt;
	DeskRequestPatch patch;
	patch.project_code = std::optional<std::string>(chosen->code);
	patch.routing_issue = std::optional<std::string>();
	patch.error = std::optional<std::string>();
	return repo_.transition(*request, patch, ports_.now());
}

std::optional<DeskRequest> DeskService::retry_launch(const std::string& id) {
	const auto request = repo_.find(id);
	if (!request || request->routing_issue != "launch") return std::nullopt;
	DeskRequestPatch patch;
	patch.state = DeskState::accepted;
	patch.routing_issue = std::optional<std::string>();
	patch.error = std::optional<std::string>();
	patch.retry_at = 0;
	//台帳へ積み直す (C++ 版)。前の台帳のタスクは spawn_id から外す
	patch.spawn_id = std::optional<std::string>();
	patch.delivery = std::optional<std::string>();
	patch.delivery_at = std::optional<std::int64_t>();
	patch.launch_deadline_at = std::optional<std::int64_t>();
	return repo_.transition(*request, patch, ports_.now());
}

std::optional<DeskRequest> DeskService::claim(const std::string& id, const std::string& runner_id) {
	const auto request = repo_.find(id);
	if (!request || request->state != DeskState::running || !request->task_reference || !request->spawn_id) return std::nullopt;
	if (!ports_.lease_holder) return std::nullopt;
	const auto holder = ports_.lease_holder(*request->spawn_id);
	if (!holder || *holder != runner_id) return std::nullopt;
	return request;
}

std::vector<DeskRequest> DeskService::list(std::int64_t limit) {
	return repo_.list(std::max<std::int64_t>(1, std::min<std::int64_t>(limit, 200)));
}

std::optional<DeskRequest> DeskService::get(const std::string& id) {
	return repo_.find(id);
}

bool DeskService::attach_thread(const std::string& id, const std::string& thread_id) {
	return repo_.attach_thread(id, thread_id);
}

} // namespace concordia::desk
