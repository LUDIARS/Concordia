// Domain: http-interface
#include "http/owner_entry_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/proposal_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "taskflow/collation.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
using lapilli::text::js_length;
using lapilli::text::js_trim;
using projects::ProjectCodeRow;
using proposals::Once;
using proposals::OwnerProof;
using proposals::ProposalError;

namespace {

constexpr std::string_view kWidget = "/v1/owner-entry";
constexpr std::string_view kRemote = "/v1/remote-owner-entry";
constexpr std::size_t kBodyLimit = 1024 * 1024;
constexpr std::size_t kTokenMin = 32;
constexpr std::int64_t kSearchLimit = 200;

ProposalError bad_input(const char* error, const std::string& message) { return {400, Json{{"error", error}, {"message", message}}}; }

const Json* field(const Json& body, const char* name) {
	const auto it = body.find(name);
	return it == body.end() ? nullptr : &*it;
}

//呼ぶ側の鍵を確かめる。通せば nullopt。name は widget か remote
std::optional<ServerResponse> caller_rejection(const ServerRequest& request, const RequestContext& context, const std::string& name, const std::optional<std::string>& configured) {
	if (!is_direct_loopback(request, context)) return error_response(403, "loopback_required");
	if (!configured || js_length(*configured) < kTokenMin) return error_response(403, name + "_caller_token_not_configured");
	const auto presented = js_trim(request.header("x-concordia-" + name + "-caller").value_or(""));
	if (presented.empty()) return error_response(401, name + "_caller_token_required");
	if (!lapilli::crypto::constant_time_equal(lapilli::crypto::sha256_raw(presented), lapilli::crypto::sha256_raw(*configured))) {
		return error_response(403, name + "_caller_token_mismatch");
	}
	return std::nullopt;
}

//code (大小も同じ → 大小を無視) → プロジェクト名の順に探す
std::optional<ProjectCodeRow> find_project(const std::vector<ProjectCodeRow>& rows, const std::string& raw) {
	const auto name = js_trim(raw);
	if (name.empty()) return std::nullopt;
	const auto pick = [&](const auto& matches) -> std::optional<ProjectCodeRow> {
		const auto it = std::find_if(rows.begin(), rows.end(), matches);
		return it == rows.end() ? std::nullopt : std::optional(*it);
	};
	if (auto row = pick([&](const ProjectCodeRow& r) { return r.code == name; })) return row;
	if (auto row = pick([&](const ProjectCodeRow& r) { return lapilli::text::ascii_iequals(r.code, name); })) return row;
	return pick([&](const ProjectCodeRow& r) { return lapilli::text::ascii_iequals(r.project, name); });
}
ProjectCodeRow required_project(const OwnerEntryRouteDeps& deps, const std::string& name) {
	auto row = find_project(deps.projects->list(), name);
	if (!row) throw ProposalError(400, Json{{"error", "unknown_project"}, {"project", name}});
	return *row;
}

//指示の最初の行
std::string instruction_title(const std::string& text) {
	for (const auto& line : lapilli::text::split(text, '\n')) {
		if (const auto trimmed = js_trim(line); !trimmed.empty()) return lapilli::text::js_slice(trimmed, 0, 120);
	}
	return lapilli::text::js_slice(js_trim(text), 0, 120);
}

struct Instruction {
	std::string request_id;
	std::string text;
	std::optional<std::string> task_reference;
	std::optional<std::string> note;
	Json run;	//Service::run の本文
	proposals::Draft draft;
	OwnerProof proof = OwnerProof::widget_device;
	std::string issued_by = "owner";
};

//提案を作り (同じタスクの提案があればそれを使い)、実行する。答えの body は呼ぶ側が作る
proposals::RunOutcome run_instruction(const OwnerEntryRouteDeps& deps, Instruction input) {
	auto& service = *deps.service;
	std::string proposal_id;
	auto note = input.note;
	if (input.task_reference) {
		proposals::ListQuery query;
		query.kind = "owner-task";
		query.limit = kSearchLimit;
		for (const auto& row : proposals::list_proposals(service.store(), query)) {
			if (org::text_of(row, "task_reference") != input.task_reference) continue;
			proposal_id = row.at("id").get<std::string>();
			//題材はタスクの提案のまま、違う文は追加の指示にする
			if (input.text != row.at("body").get<std::string>()) note = note ? lapilli::text::js_slice(input.text + "\n\n" + *note, 0, 4000) : input.text;
			break;
		}
	}
	if (proposal_id.empty()) {
		input.draft.kind = "owner-task";
		input.draft.body = input.text;
		input.draft.task_reference = input.task_reference;
		proposal_id = service.create(input.draft).proposal.at("id").get<std::string>();
	}
	if (note) input.run["note"] = *note;
	input.run["request_id"] = input.request_id;
	return service.run(proposal_id, input.run, input.proof, input.issued_by);
}

Once::Result failed_result(const std::string& request_id, const proposals::RunOutcome& outcome) {
	return {{502, Json{{"ok", false}, {"error", outcome.error}, {"request_id", request_id}, {"status", "launch_failed"}, {"proposal_id", outcome.proposal.at("id")},
					  {"ticket_id", outcome.proposal.at("ticket_id")}}},
		true};
}

// ---- ウィジェット ----

ServerResponse options(const OwnerEntryRouteDeps& deps) {
	auto rows = deps.projects->list();
	std::stable_sort(rows.begin(), rows.end(), [](const ProjectCodeRow& a, const ProjectCodeRow& b) { return taskflow::locale_compare(a.code, b.code) < 0; });
	Json listed = Json::array();
	for (const auto& row : rows) listed.push_back(Json{{"code", row.code}, {"project", row.project}});
	return json_response(200, Json{{"projects", listed}, {"sessions", Json::array()}, {"commanders", proposals::commanders()}});
}

const zod::Type& task_schema() {
	static const zod::Type kSchema = zod::object({{"request_id", zod::string().uuid()}, {"project", zod::string().trim().min(1).max(128)}, {"title", zod::string().trim().min(1).max(400)},
		{"body", zod::string().trim().min(1).max(15000)}, {"kind", zod::string().trim().min(1).max(50).optional()},
		{"due_at", zod::string().datetime_offset().nullable().optional()}}).strict();
	return kSchema;
}
const zod::Type& instruction_schema() {
	static const zod::Type kSchema = zod::object({{"request_id", zod::string().uuid()}, {"project", zod::string().trim().min(1).max(128)}, {"text", zod::string().trim().min(1).max(15000)},
		{"task_reference", zod::string().trim().min(1).max(256).nullable().optional()}, {"stages", zod::unknown().optional()}, {"commander", zod::unknown().optional()}}).strict();
	return kSchema;
}
const zod::Type& session_input_schema() {
	static const zod::Type kSchema = zod::object({{"request_id", zod::string().uuid()}, {"session_id", zod::string().trim().min(1).max(128)}, {"text", zod::string().min(1).max(4000)}}).strict();
	return kSchema;
}
Json parsed_body(const zod::Type& schema, const ServerRequest& request, const char* error) {
	const auto parsed = schema.parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) throw bad_input(error, parsed.message());
	return *parsed.value;
}

bool is_implementation(const std::string& kind) {
	const auto name = lapilli::text::ascii_lower(js_trim(kind));
	return name == "実装" || name == "implement" || name == "implementation" || name == "feature";
}

ServerResponse create_task(const OwnerEntryRouteDeps& deps, const ServerRequest& request) {
	const auto input = parsed_body(task_schema(), request, "invalid_owner_entry_task");
	const auto project = required_project(deps, input.at("project").get<std::string>());
	if (!deps.create_task) return error_response(503, "actio_task_store_unavailable");
	const auto request_id = input.at("request_id").get<std::string>();
	const auto answer = deps.once->run("tasks", request_id, [&]() -> Once::Result {
		const auto kind = org::text_of(input, "kind").value_or("実装");
		const auto source_ref = "owner-entry:widget:" + request_id;
		const OwnerTask wanted{project.repo_path, source_ref, input.at("title").get<std::string>(), input.at("body").get<std::string>(), kind, org::text_of(input, "due_at")};
		OwnerTaskCreated task;
		try {
			task = deps.create_task(wanted);
		} catch (const std::exception&) {
			throw ProposalError(503, Json{{"error", "owner_entry_task_failed"}});
		}
		Json body{{"ok", true}, {"request_id", request_id}, {"reference", task.reference}, {"project", project.code}, {"repo_path", task.repo_path}, {"kind", kind}, {"status", task.status}};
		if (is_implementation(kind)) {
			const proposals::Draft draft{"owner-task", "owner-entry:widget:task:" + request_id, project.code, wanted.title, wanted.body, task.reference, std::nullopt, source_ref, "owner-widget"};
			body["proposal_id"] = deps.service->create(draft).proposal.at("id");
		}
		return {{201, body}, true};
	});
	return json_response(answer.status, answer.body);
}

ServerResponse widget_instruction(const OwnerEntryRouteDeps& deps, const ServerRequest& request) {
	const auto parsed = parsed_body(instruction_schema(), request, "invalid_owner_entry_instruction");
	const auto* stages = field(parsed, "stages");
	const auto* commander = field(parsed, "commander");
	Instruction input;
	input.run = Json{{"stages", stages ? proposals::validate_stages(stages) : proposals::stages()}, {"commander", commander ? proposals::validate_commander(commander) : "claude"}};
	const auto project = required_project(deps, parsed.at("project").get<std::string>());
	input.request_id = parsed.at("request_id").get<std::string>();
	input.text = parsed.at("text").get<std::string>();
	input.task_reference = org::text_of(parsed, "task_reference");
	input.draft.source_key = "owner-entry:widget:instruction:" + input.request_id;
	input.draft.project = project.code;
	input.draft.title = instruction_title(input.text);
	input.draft.origin_ref = "owner-entry:widget:" + input.request_id;
	input.draft.issuer = "owner-widget";
	const auto answer = deps.once->run("instructions", input.request_id, [&]() -> Once::Result {
		const auto outcome = run_instruction(deps, input);
		if (!outcome.launched) return failed_result(input.request_id, outcome);
		const auto& row = outcome.proposal;
		Json body{{"ok", true}, {"request_id", input.request_id}, {"status", "launched"}, {"proposal_id", row.at("id")}, {"ticket_id", row.at("ticket_id")}, {"launch_origin", "self"},
			{"owner_entry", "widget"}, {"session_id", row.at("launched_session_id")}};
		if (outcome.task_id) body["spawn_id"] = *outcome.task_id;
		body["replayed"] = outcome.replayed;
		return {{200, body}, true};
	});
	return json_response(answer.status, answer.body);
}

std::optional<ServerResponse> widget(const OwnerEntryRouteDeps& deps, const ServerRequest& request, const std::string& rest) {
	if (rest == "options" && is_read(request)) return options(deps);
	if (request.method != "POST") return std::nullopt;
	std::optional<std::string> reason;
	try {
		reason = deps.device_keys->reject(request.header("x-concordia-owner-device"), request.path);
	} catch (const std::exception&) {
		return error_response(503, proposals::kDeviceKeyUnavailable);
	}
	if (reason) return json_response(403, Json{{"error", "owner_device_key_rejected"}, {"reason", *reason}});
	if (!deps.write_enabled) return error_response(503, "launch_proposals_disabled");
	if (rest == "tasks") return create_task(deps, request);
	if (rest == "instructions") return widget_instruction(deps, request);
	if (rest != "session-inputs") return std::nullopt;
	(void)parsed_body(session_input_schema(), request, "invalid_owner_entry_session_input");
	return error_response(404, "session_not_found");
}

// ---- リモート MCP ----

const zod::Type& remote_schema() {
	const auto clean = [](const char* name, std::size_t max) {
		return zod::string().trim().min(1).max(max).refine([](const Json& value) { return !proposals::has_control_char(value.get<std::string>()); },
			std::string(name) + " must not contain control characters");
	};
	static const zod::Type kSchema = zod::object({{"request_id", clean("request_id", 128)}, {"project", clean("project", 128)}, {"title", zod::string().trim().min(1).max(400).nullable().optional()},
		{"text", zod::string().trim().min(1).max(32000)}, {"task_reference", clean("task_reference", 256).nullable().optional()}, {"stages", zod::unknown().optional()},
		{"commander", zod::unknown().optional()}, {"target", zod::unknown().optional()}, {"note", zod::string().trim().max(4000).nullable().optional()},
		{"issuer", clean("issuer", 64).nullable().optional()}}).strict();
	return kSchema;
}

ServerResponse remote_instruction(const OwnerEntryRouteDeps& deps, const ServerRequest& request) {
	const auto parsed = parsed_body(remote_schema(), request, "invalid_remote_owner_entry_instruction");
	const auto* stages = field(parsed, "stages");
	const auto* commander = field(parsed, "commander");
	Instruction input;
	input.proof = OwnerProof::remote_caller;
	input.run = Json{{"stages", stages ? proposals::validate_stages(stages) : proposals::stages()}, {"commander", commander ? proposals::validate_commander(commander) : "claude"},
		{"target", proposals::validate_target(field(parsed, "target"))}};
	const auto project = required_project(deps, parsed.at("project").get<std::string>());
	input.request_id = parsed.at("request_id").get<std::string>();
	input.text = parsed.at("text").get<std::string>();
	input.task_reference = org::text_of(parsed, "task_reference");
	if (const auto note = org::text_of(parsed, "note"); note && !note->empty()) input.note = note;
	//名乗った名前は記録するだけで、何を許すかは変えない
	const auto issuer = org::text_of(parsed, "issuer");
	if (issuer) input.issued_by = "owner:" + *issuer;
	input.draft.source_key = "remote-owner-entry:instruction:" + input.request_id;
	input.draft.project = project.code;
	input.draft.title = org::text_of(parsed, "title").value_or(instruction_title(input.text));
	input.draft.preferred_target = input.run.at("target").get<std::string>();
	input.draft.origin_ref = "remote-owner-entry:" + input.request_id;
	input.draft.issuer = issuer.value_or("remote-mcp");
	const auto answer = deps.once->run("remote-owner-entry:instructions", input.request_id, [&]() -> Once::Result {
		const auto outcome = run_instruction(deps, input);
		if (!outcome.launched) return failed_result(input.request_id, outcome);
		const auto& row = outcome.proposal;
		const auto chosen = [&](const char* column, const char* name) { return row.at(column).is_null() ? input.run.at(name) : row.at(column); };
		Json body{{"ok", true}, {"request_id", input.request_id}, {"status", "launched"}, {"proposal_id", row.at("id")}, {"ticket_id", row.at("ticket_id")},
			{"issued_via", "remote-instruction"}, {"evidence", "remote-caller-token"}, {"launch_origin", "self"}, {"owner_entry", "remote-mcp"},
			{"session_id", row.at("launched_session_id")}};
		if (outcome.task_id) body["spawn_id"] = *outcome.task_id;
		body["stages"] = chosen("selected_stages", "stages");
		body["commander"] = chosen("selected_commander", "commander");
		body["target"] = chosen("selected_target", "target");
		body["issuer"] = row.at("issuer");
		body["replayed"] = outcome.replayed;
		return {{200, body}, true};
	});
	return json_response(answer.status, answer.body);
}

Json progress_of(const OwnerEntryRouteDeps& deps, const Json& row) {
	const auto launched = org::text_of(row, "launched_session_id").value_or("");
	Json task = nullptr;
	if (deps.federation_task && launched.starts_with(proposals::kFederationPrefix)) {
		if (auto found = deps.federation_task(launched.substr(proposals::kFederationPrefix.size()))) task = std::move(*found);
	}
	return Json{{"proposal", row}, {"session", nullptr}, {"task", task}};
}

ServerResponse progress(const OwnerEntryRouteDeps& deps, const ServerRequest& request) {
	proposals::ListQuery query;
	read_proposal_filters(request, query);
	const auto limit = query.limit;
	const auto offset = query.offset;
	const auto wanted = js_trim(lapilli::url::query_get(lapilli::url::parse_query(request.query), "project").value_or(""));
	if (!wanted.empty()) {
		query.limit = kSearchLimit;
		query.offset = 0;
	}
	auto rows = proposals::list_proposals(deps.service->store(), query);
	if (!wanted.empty()) {
		const auto project = find_project(deps.projects->list(), wanted);
		std::erase_if(rows, [&](const Json& row) {
			const auto name = js_trim(org::text_of(row, "project").value_or(""));
			return !lapilli::text::ascii_iequals(name, project ? project->code : wanted) && !lapilli::text::ascii_iequals(name, project ? project->project : wanted);
		});
		const auto total = static_cast<std::int64_t>(rows.size());
		rows.erase(rows.begin(), rows.begin() + std::min(offset, total));
		if (static_cast<std::int64_t>(rows.size()) > limit) rows.resize(static_cast<std::size_t>(limit));
	}
	Json counts{{"total", rows.size()}};
	for (const auto& state : proposals::states()) counts[state] = 0;
	Json items = Json::array();
	for (const auto& row : rows) {
		const auto state = row.at("state").get<std::string>();
		counts[state] = counts.at(state).get<int>() + 1;
		items.push_back(progress_of(deps, row));
	}
	return json_response(200, Json{{"items", items}, {"counts", counts}, {"limit", limit}, {"offset", offset}});
}

std::optional<ServerResponse> remote(const OwnerEntryRouteDeps& deps, const ServerRequest& request, const std::string& rest) {
	const auto parts = path_segments(rest);
	if (parts.size() == 1 && parts[0] == "instructions" && request.method == "POST") {
		if (!deps.write_enabled) return error_response(503, "launch_proposals_disabled");
		return remote_instruction(deps, request);
	}
	if (!is_read(request)) return std::nullopt;
	if (parts.size() == 1 && parts[0] == "progress") return progress(deps, request);
	if (parts.size() != 2 || parts[0] != "proposals") return std::nullopt;
	const auto row = proposals::find_proposal(deps.service->store(), parts[1]);
	return row ? json_response(200, progress_of(deps, *row)) : error_response(404, "launch_proposal_not_found");
}

} // namespace

std::optional<ServerResponse> handle_owner_entry(const OwnerEntryRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto widget_rest = path_below(request.path, kWidget);
	const auto remote_rest = path_below(request.path, kRemote);
	if (!widget_rest && !remote_rest) return std::nullopt;
	return answer_proposals(proposals::kProposalUnavailable, [&]() -> ServerResponse {
		if (auto refused = widget_rest ? caller_rejection(request, context, "widget", deps.widget_token) : caller_rejection(request, context, "remote", deps.remote_token)) return *refused;
		if (!deps.service || !deps.device_keys || !deps.once || !deps.projects) return error_response(503, proposals::kProposalUnavailable);
		const auto response = widget_rest ? widget(deps, request, *widget_rest) : remote(deps, request, *remote_rest);
		return response ? *response : error_response(404, "not_found");
	});
}

bool owner_entry_needs_lane(const ServerRequest& request) { return request.path.starts_with(kWidget) || request.path.starts_with(kRemote); }

} // namespace concordia::http
