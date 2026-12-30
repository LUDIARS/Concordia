// Lictor の会話状況リレーの受け口。説明は session_routes.hpp。
#include "http/session_routes.hpp"

#include "http/local_operator.hpp"
#include "desk/policy.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kSessionsPath = "/v1/sessions";
constexpr std::string_view kStatPrefix = "/v1/stat/";
constexpr std::string_view kConflictsPath = "/v1/monitor/conflicts";
//transcript frame は大きくなりうる (tool_result 等)。サーバの本文上限 (1MiB) の内側で受ける
constexpr std::size_t kMaxBodyBytes = 1024 * 1024;

ServerResponse json_response(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse error_response(int status, const std::string& code) {
	return json_response(status, Json{{"error", code}});
}

Json nullable(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }
Json nullable(const std::optional<std::int64_t>& value) { return value ? Json(*value) : Json(nullptr); }

Json parse_stored(const std::optional<std::string>& raw) {
	if (!raw) return Json(nullptr);
	const auto parsed = lapilli::json::try_parse(*raw);
	return parsed ? *parsed : Json(*raw);
}

//TS 版 serializeSession のうち、保存している列の分 (work_phase 等の算出は持たない)
Json session_json(const sessions::SessionRow& row) {
	Json out = Json::object();
	out["id"] = row.id;
	out["provider"] = row.provider;
	out["repo_path"] = row.repo_path;
	out["repo_origin"] = nullable(row.repo_origin);
	out["target_project"] = nullable(row.target_project);
	out["branch"] = nullable(row.branch);
	out["host"] = row.host;
	out["team_id"] = nullable(row.team_id);
	out["department_id"] = nullable(row.department_id);
	out["started_at"] = row.started_at;
	out["ended_at"] = nullable(row.ended_at);
	out["status"] = row.status;
	out["last_seen_at"] = row.last_seen_at;
	out["current_task"] = nullable(row.current_task);
	out["transcript_path"] = nullable(row.transcript_path);
	out["active_repos"] = parse_stored(row.active_repos);
	out["escalation_mode"] = row.escalation_mode == 1;
	// Project only the fields used by the local status client. Never return enrollment material.
	const auto stored = parse_stored(row.metadata);
	Json visible = Json::object();
	if (stored.is_object()) {
		for (const auto* key : {"wrapped_by", "role_label", "lictor_port", "lictor_pid"}) {
			const auto it = stored.find(key);
			if (it != stored.end() && (it->is_string() || it->is_number_integer())) visible[key] = *it;
		}
	}
	out["metadata"] = std::move(visible);
	return out;
}

Json working_targets_json(const sessions::SessionRow& row) {
	Json list = Json::array();
	const auto metadata = parse_stored(row.metadata);
	if (metadata.is_object()) {
		const auto it = metadata.find("working_targets");
		if (it != metadata.end() && it->is_array()) {
			for (const auto& item : *it) {
				if (!item.is_object()) continue;
				const auto repo = item.find("repo");
				const auto branch = item.find("branch");
				if (repo == item.end() || !repo->is_string() || repo->get<std::string>().empty()) continue;
				if (branch == item.end() || !branch->is_string() || branch->get<std::string>().empty()) continue;
				Json target = Json::object();
				target["repo"] = repo->get<std::string>();
				target["branch"] = branch->get<std::string>();
				const auto source = item.find("source");
				target["source"] = source != item.end() && source->is_string() && source->get<std::string>() == "inferred"
					? "inferred"
					: "explicit";
				const auto registered = item.find("registered_at");
				target["registered_at"] = registered != item.end() && registered->is_number() ? *registered : Json(0);
				list.push_back(std::move(target));
			}
		}
	}
	return list;
}

//保存して読み直した登録 (TS 版 serializeRegistration)
Json registration_json(const sessions::SessionRow& row) {
	Json out = Json::object();
	out["repo_path"] = row.repo_path;
	out["branch"] = nullable(row.branch);
	out["target_project"] = nullable(row.target_project);
	out["working_targets"] = working_targets_json(row);
	return out;
}

std::optional<Json> read_json(const ServerRequest& request) {
	if (request.body.size() > kMaxBodyBytes) return std::nullopt;
	lapilli::json::JsonLimits limits;
	limits.max_bytes = kMaxBodyBytes;
	return lapilli::json::try_parse(request.body, limits);
}

std::optional<std::string> query_value(const std::string& query, std::string_view name) {
	std::size_t at = 0;
	while (at <= query.size()) {
		const std::size_t end = std::min(query.find('&', at), query.size());
		const std::string_view part(query.data() + at, end - at);
		const std::size_t eq = part.find('=');
		if (part.substr(0, eq) == name) {
			const auto raw = eq == std::string_view::npos ? std::string_view() : part.substr(eq + 1);
			std::string plus_decoded(raw);
			std::replace(plus_decoded.begin(), plus_decoded.end(), '+', ' ');
			const auto decoded = lapilli::url::decode_uri_component(plus_decoded);
			return decoded ? *decoded : std::string(raw);
		}
		at = end + 1;
	}
	return std::nullopt;
}

std::string decode_id(std::string_view raw) {
	const auto decoded = lapilli::url::decode_uri_component(raw);
	return decoded ? *decoded : std::string(raw);
}

//文字列の項目。送られていなければ nullopt、型が違えば error に文言
struct StringField {
	bool present = false;
	bool null = false;
	std::optional<std::string> value;
	std::optional<std::string> error;
};

StringField string_field(const Json& body, const std::string& name, bool nullable_) {
	const auto it = body.find(name);
	if (it == body.end()) return {};
	if (it->is_null() && nullable_) return {true, true, std::nullopt, std::nullopt};
	if (!it->is_string()) return {true, false, std::nullopt, name + " must be a string"};
	return {true, false, it->get<std::string>(), std::nullopt};
}

bool is_provider(const std::string& value) {
	static const std::set<std::string> providers = {"claude-code", "gemini-cli", "antigravity-cli", "grok-cli",
		"codex-cli", "codex-sdk", "local-llm", "unknown"};
	return providers.count(value) > 0;
}

bool absolute_path(const std::string& path) {
	if (!path.empty() && (path.front() == '/' || path.front() == '\\')) return true;
	//Windows のドライブ (C:\... / C:/...)
	return path.size() >= 3 && ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
		path[1] == ':' && (path[2] == '\\' || path[2] == '/');
}

} // namespace

bool session_routes_need_lane(const ServerRequest& request) {
	if (request.path == kSessionsPath || request.path.rfind(std::string(kSessionsPath) + "/", 0) == 0) return true;
	if (request.path.rfind(std::string(kStatPrefix), 0) == 0) return true;
	return request.path == kConflictsPath;
}

std::optional<ServerResponse> handle_sessions(const SessionRouteDeps& deps, const ServerRequest& request,
	const RequestContext& context) {
	if (!session_routes_need_lane(request)) return std::nullopt;
	if (!deps.repo) return std::nullopt;	//CONCORDIA_SESSIONS が切なら生やさない (404)
	if (!local_operator(request, context)) {
		const auto g = verified_relay(deps.verify_relay, request, context);
		if (!g || g->op != RelayOp::event || request.method != "POST" ||
			request.path != std::string(kSessionsPath) + "/" + g->resource + "/event")
			return error_response(403, "forbidden");
		const auto row = deps.repo->find(g->resource);
		if (!row || row->status != "active" || row->target_project != g->project)
			return error_response(403, "forbidden");
	}
	auto& repo = *deps.repo;
	const std::int64_t now_sec = (deps.now_ms ? deps.now_ms() : shared::now_ms()) / 1000;
	try {
		//GET /v1/monitor/conflicts?repo=&branch=&exclude_session= (TS 版 monitor.ts)
		if (request.path == kConflictsPath) {
			if (request.method != "GET" && request.method != "HEAD") return error_response(405, "method_not_allowed");
			const auto repo_query = desk::js_trim_all(query_value(request.query, "repo").value_or(""));
			if (repo_query.empty()) return error_response(400, "repo query param required");
			const auto branch_query = desk::js_trim_all(query_value(request.query, "branch").value_or(""));
			const std::optional<std::string> caller_branch =
				branch_query.empty() ? std::nullopt : std::optional<std::string>(branch_query);
			const auto exclude = desk::js_trim_all(query_value(request.query, "exclude_session").value_or(""));
			Json conflicts = Json::array();
			std::map<std::string, std::int64_t> by_branch;
			for (const auto& row : repo.list_active()) {
				if (row.id == exclude) continue;
				if (row.repo_path != repo_query && row.repo_origin != std::optional<std::string>(repo_query)) continue;
				by_branch[row.branch.value_or("(detached)")] += 1;
				if (row.branch == caller_branch) conflicts.push_back(session_json(row));
			}
			Json branches = Json::array();
			for (const auto& [branch, count] : by_branch) branches.push_back(Json{{"branch", branch}, {"count", count}});
			Json out = Json::object();
			out["repo"] = repo_query;
			out["branch"] = nullable(caller_branch);
			out["workspace_root"] = false;
			out["conflicts"] = std::move(conflicts);
			out["branches"] = std::move(branches);
			return json_response(200, out);
		}
		//POST /v1/stat/:id (保存のみ、TS 版 stat.ts)
		if (request.path.rfind(std::string(kStatPrefix), 0) == 0) {
			const auto id = decode_id(std::string_view(request.path).substr(kStatPrefix.size()));
			if (id.empty() || id.find('/') != std::string::npos) return error_response(404, "not_found");
			if (request.method != "POST") return error_response(405, "method_not_allowed");
			const auto body = read_json(request);
			if (!body || !body->is_object()) return error_response(400, "invalid_body");
			const auto payload = body->find("payload");
			if (payload == body->end() || !payload->is_object()) return error_response(400, "payload must be an object");
			std::int64_t ts = now_sec;
			if (const auto ts_it = body->find("ts"); ts_it != body->end()) {
				if (!ts_it->is_number_integer() || ts_it->get<std::int64_t>() <= 0) {
					return error_response(400, "ts must be a positive integer");
				}
				ts = ts_it->get<std::int64_t>();
			}
			const auto row_id = repo.append_stat(id, ts, lapilli::json::stringify(*payload));
			if (!row_id) return error_response(404, "session not found");
			return json_response(200, Json{{"ok", true}, {"id", *row_id}, {"ts", ts}});
		}
		if (request.path == kSessionsPath) {
			if (request.method == "POST") {
				const auto body = read_json(request);
				if (!body || !body->is_object()) return error_response(400, "invalid_body");
				const auto id = string_field(*body, "id", false);
				const auto provider = string_field(*body, "provider", false);
				const auto repo_path = string_field(*body, "repo_path", false);
				const auto host = string_field(*body, "host", false);
				for (const auto* field : {&id, &provider, &repo_path, &host}) {
					if (field->error) return error_response(400, *field->error);
					if (!field->present || !field->value || field->value->empty()) {
						return error_response(400, "id, provider, repo_path and host are required");
					}
				}
				if (id.value->size() > 128) return error_response(400, "id must be at most 128 characters");
				if (!is_provider(*provider.value)) return error_response(400, "unknown provider");
				const auto repo_origin = string_field(*body, "repo_origin", true);
				const auto branch = string_field(*body, "branch", true);
				const auto transcript_path = string_field(*body, "transcript_path", true);
				const auto target_project = string_field(*body, "target_project", true);
				for (const auto* field : {&repo_origin, &branch, &transcript_path, &target_project}) {
					if (field->error) return error_response(400, *field->error);
				}
				sessions::RegisterSessionInput input;
				input.id = *id.value;
				input.provider = *provider.value;
				input.repo_path = *repo_path.value;
				input.host = *host.value;
				if (repo_origin.present) input.repo_origin = repo_origin.value;
				if (branch.present) input.branch = branch.value;
				if (transcript_path.present) input.transcript_path = transcript_path.value;
				if (target_project.present) input.target_project = target_project.value;
				if (const auto it = body->find("metadata"); it != body->end()) {
					if (!it->is_object()) return error_response(400, "metadata must be an object");
					input.metadata = lapilli::json::stringify(*it);
				}
				if (const auto it = body->find("active_repos"); it != body->end()) {
					if (!it->is_array() ||
						!std::all_of(it->begin(), it->end(),
							[](const Json& item) { return item.is_string() && !item.get<std::string>().empty(); })) {
						return error_response(400, "active_repos must be an array of strings");
					}
					input.active_repos = lapilli::json::stringify(*it);
				}
				const auto registered = repo.register_session(input, now_sec);
				if (deps.log) {
					deps.log(std::string("session registered id=") + registered.row.id +
						(registered.created ? " (new)" : " (existing)"));
				}
				//Lictor が読むのは session_secret (任意)・persona (任意)・session.metadata.role_label (任意)。
				//秘密は発行しない (認証済みローカル管理者に限定) ので、session だけを返す
				Json out = Json::object();
				out["session"] = session_json(registered.row);
				out["peers"] = Json::array();
				out["lost_candidates"] = Json::array();
				return json_response(200, out);
			}
			if (request.method == "GET" || request.method == "HEAD") {
				std::int64_t limit = 200;
				if (const auto raw = query_value(request.query, "limit")) {
					char* end = nullptr;
					const double value = std::strtod(raw->c_str(), &end);
					if (end == raw->c_str() + raw->size() && std::isfinite(value)) {
						limit = std::max<std::int64_t>(1, std::min<std::int64_t>(500, static_cast<std::int64_t>(value)));
					}
				}
				std::int64_t offset = 0;
				if (const auto raw = query_value(request.query, "offset")) {
					char* end = nullptr;
					const double value = std::strtod(raw->c_str(), &end);
					if (end == raw->c_str() + raw->size() && std::isfinite(value) && value > 0) {
						offset = static_cast<std::int64_t>(value);
					}
				}
				const auto status = query_value(request.query, "status");
				const auto rows = repo.list(status && !status->empty() ? status : std::nullopt, limit + offset);
				Json list = Json::array();
				for (std::size_t i = static_cast<std::size_t>(offset); i < rows.size(); ++i) {
					list.push_back(session_json(rows[i]));
				}
				return json_response(200, Json{{"sessions", list}, {"limit", limit}, {"offset", offset}});
			}
			return error_response(405, "method_not_allowed");
		}
		// /v1/sessions/:id[/...]
		const auto rest = std::string_view(request.path).substr(kSessionsPath.size() + 1);
		std::string_view tail;
		std::string_view raw_id = rest;
		if (const auto slash = rest.find('/'); slash != std::string_view::npos) {
			raw_id = rest.substr(0, slash);
			tail = rest.substr(slash + 1);
		}
		const auto id = decode_id(raw_id);
		if (id.empty()) return error_response(404, "not_found");
		if (tail.empty()) {
			if (request.method == "GET" || request.method == "HEAD") {
				const auto row = repo.find(id);
				if (!row) return error_response(404, "not_found");
				Json events = Json::array();
				for (const auto& event : repo.recent_events(id, 200)) {
					Json item = Json::object();
					item["id"] = event.id;
					item["ts"] = event.ts;
					item["kind"] = event.kind;
					item["payload"] = parse_stored(event.payload);
					events.push_back(std::move(item));
				}
				const auto counts = repo.counts(id);
				Json out = Json::object();
				out["session"] = session_json(*row);
				out["events"] = std::move(events);
				out["counts"] = Json{{"events", counts.events}, {"transcripts", counts.transcripts}, {"stats", counts.stats}};
				return json_response(200, out);
			}
			if (request.method == "PATCH") {
				if (!repo.find(id)) return error_response(404, "not_found");
				const auto body = read_json(request);
				if (!body || !body->is_object()) return error_response(400, "invalid_body");
				sessions::SessionPatch patch;
				const auto current_task = string_field(*body, "current_task", false);
				const auto branch = string_field(*body, "branch", false);
				const auto repo_path = string_field(*body, "repo_path", false);
				const auto repo_origin = string_field(*body, "repo_origin", true);
				const auto transcript_path = string_field(*body, "transcript_path", true);
				const auto target_project = string_field(*body, "target_project", true);
				for (const auto* field : {&current_task, &branch, &repo_path, &repo_origin, &transcript_path, &target_project}) {
					if (field->error) return error_response(400, *field->error);
				}
				if (repo_path.present && (!repo_path.value || repo_path.value->empty())) {
					return error_response(400, "repo_path must not be empty");
				}
				if (current_task.present) patch.current_task = current_task.value;
				if (branch.present) patch.branch = branch.value;
				if (repo_path.present) patch.repo_path = repo_path.value;
				if (repo_origin.present) patch.repo_origin = repo_origin.value;
				if (transcript_path.present) patch.transcript_path = transcript_path.value;
				if (target_project.present) patch.target_project = target_project.value;
				if (const auto it = body->find("active_repos"); it != body->end()) {
					if (!it->is_array() ||
						!std::all_of(it->begin(), it->end(),
							[](const Json& item) { return item.is_string() && !item.get<std::string>().empty(); })) {
						return error_response(400, "active_repos must be an array of strings");
					}
					patch.active_repos = lapilli::json::stringify(*it);
				}
				const auto metadata_it = body->find("metadata");
				if (metadata_it != body->end() && !metadata_it->is_object()) {
					return error_response(400, "metadata must be an object");
				}
				if (metadata_it != body->end() && metadata_it->contains("concordia_spawn_id"))
					return error_response(403, "immutable_enrollment");
				const auto row = repo.patch(id, patch, now_sec);
				if (!row) return error_response(404, "not_found");
				if (metadata_it != body->end()) repo.merge_metadata(id, lapilli::json::stringify(*metadata_it));
				if (current_task.present) {
					repo.append_event(id, now_sec, "task_update",
						lapilli::json::stringify(Json{{"current_task", current_task.value.value_or("")}}));
				}
				const auto stored = repo.find(id);
				Json out = Json::object();
				out["ok"] = true;
				if (stored) out["registration"] = registration_json(*stored);
				return json_response(200, out);
			}
			if (request.method == "DELETE") {
				const auto ended = repo.end(id, now_sec);
				if (!ended) return error_response(404, "not_found");
				//report は作らない (日報の生成は持たない)。Lictor は report が無ければ何も出さない
				Json out = Json::object();
				out["ok"] = true;
				out["session"] = session_json(*ended);
				out["report"] = Json(nullptr);
				return json_response(200, out);
			}
			return error_response(405, "method_not_allowed");
		}
		if (tail == "working-targets" && request.method == "PATCH") {
			const auto row = repo.find(id);
			if (!row) return error_response(404, "not_found");
			const auto body = read_json(request);
			if (!body || !body->is_object()) return error_response(400, "invalid_working_targets");
			const auto add_it = body->find("add");
			const auto remove_it = body->find("remove");
			if (add_it == body->end() && remove_it == body->end()) {
				return error_response(400, "invalid_working_targets");
			}
			std::optional<std::pair<std::string, std::string>> add;
			std::optional<std::string> remove;
			if (add_it != body->end()) {
				if (!add_it->is_object()) return error_response(400, "invalid_working_targets");
				const auto repo_field = string_field(*add_it, "repo", false);
				const auto branch_field = string_field(*add_it, "branch", false);
				if (!repo_field.value || !branch_field.value) return error_response(400, "invalid_working_targets");
				const auto repo_trimmed = desk::js_trim_all(*repo_field.value);
				const auto branch_trimmed = desk::js_trim_all(*branch_field.value);
				if (repo_trimmed.empty() || repo_trimmed.size() > 1024 || !absolute_path(repo_trimmed) ||
					branch_trimmed.empty() || branch_trimmed.size() > 256) {
					return error_response(400, "invalid_working_targets");
				}
				add = {repo_trimmed, branch_trimmed};
			}
			if (remove_it != body->end()) {
				if (!remove_it->is_object()) return error_response(400, "invalid_working_targets");
				const auto repo_field = string_field(*remove_it, "repo", false);
				if (!repo_field.value) return error_response(400, "invalid_working_targets");
				const auto repo_trimmed = desk::js_trim_all(*repo_field.value);
				if (repo_trimmed.empty() || repo_trimmed.size() > 1024 || !absolute_path(repo_trimmed)) {
					return error_response(400, "invalid_working_targets");
				}
				remove = repo_trimmed;
			}
			Json targets = working_targets_json(*row);
			if (remove) {
				Json kept = Json::array();
				for (const auto& item : targets) {
					if (item.at("repo").get<std::string>() != *remove) kept.push_back(item);
				}
				targets = std::move(kept);
			}
			if (add) {
				Json kept = Json::array();
				for (const auto& item : targets) {
					if (item.at("repo").get<std::string>() != add->first) kept.push_back(item);
				}
				Json target = Json::object();
				target["repo"] = add->first;
				target["branch"] = add->second;
				target["source"] = "explicit";
				target["registered_at"] = now_sec;
				kept.push_back(std::move(target));
				while (kept.size() > 8) kept.erase(kept.begin());
				targets = std::move(kept);
			}
			repo.merge_metadata(id, lapilli::json::stringify(Json{{"working_targets", targets}}));
			const auto stored = repo.find(id);
			if (!stored) return error_response(404, "not_found");
			return json_response(200, Json{{"ok", true}, {"registration", registration_json(*stored)}});
		}
		if (tail == "working-targets" && (request.method == "GET" || request.method == "HEAD")) {
			const auto row = repo.find(id);
			if (!row) return error_response(404, "not_found");
			return json_response(200, registration_json(*row));
		}
		if (tail == "session-end-done" && request.method == "POST") {
			if (!repo.session_end_done(id, now_sec)) return error_response(404, "not_found");
			return json_response(200, Json{{"ok", true}});
		}
		if (tail == "launch-stage" && request.method == "POST") {
			const auto body = read_json(request);
			if (!body || !body->is_object()) return error_response(400, "invalid_body");
			//起動段階 ({stage, status, result?/reason?}) は event として残す (受け口は保存のみ)
			if (!repo.append_event(id, now_sec, "launch_stage", lapilli::json::stringify(*body))) {
				return error_response(404, "not_found");
			}
			return json_response(200, Json{{"ok", true}});
		}
		if (tail == "event" && request.method == "POST") {
			if (!repo.find(id)) return error_response(404, "not_found");
			const auto body = read_json(request);
			if (!body || !body->is_object()) return error_response(400, "invalid_body");
			const auto kind = string_field(*body, "kind", false);
			if (!kind.value || kind.value->empty() || kind.value->size() > 64) {
				return error_response(400, "kind must be 1-64 characters");
			}
			Json payload = Json::object();
			if (const auto it = body->find("payload"); it != body->end()) {
				if (!it->is_object()) return error_response(400, "payload must be an object");
				payload = *it;
			}
			std::int64_t ts = now_sec;
			if (const auto it = body->find("ts"); it != body->end()) {
				if (!it->is_number_integer() || it->get<std::int64_t>() <= 0) {
					return error_response(400, "ts must be a positive integer");
				}
				ts = it->get<std::int64_t>();
			}
			if (!repo.append_event(id, ts, *kind.value, lapilli::json::stringify(payload))) {
				return error_response(404, "not_found");
			}
			return json_response(200, Json{{"ok", true}});
		}
		if (tail == "transcript-frame" && request.method == "POST") {
			if (!repo.find(id)) return error_response(404, "not_found");
			const auto body = read_json(request);
			if (!body || !body->is_object()) return error_response(400, "invalid_body");
			const auto seq_it = body->find("seq");
			if (seq_it == body->end() || !seq_it->is_number_integer() || seq_it->get<std::int64_t>() < 0) {
				return error_response(400, "seq must be a non-negative integer");
			}
			const auto kind = string_field(*body, "kind", false);
			if (!kind.value || kind.value->empty() || kind.value->size() > 64) {
				return error_response(400, "kind must be 1-64 characters");
			}
			const auto payload_it = body->find("payload");
			if (payload_it == body->end()) return error_response(400, "payload is required");
			const auto persisted = repo.append_transcript(id, seq_it->get<std::int64_t>(), now_sec, *kind.value,
				lapilli::json::stringify(*payload_it));
			if (!persisted) return error_response(404, "not_found");
			return json_response(200, Json{{"ok", true}, {"persisted", *persisted}});
		}
		if (tail == "pending-tasks" && (request.method == "GET" || request.method == "HEAD")) {
			const auto row = repo.find(id);
			if (!row) return error_response(404, "not_found");
			if (row->status == "active") repo.touch(id, now_sec);
			//配送 (pending task のキュー) は持たない。Lictor は {tasks:[]} で静かに回る
			return json_response(200, Json{{"tasks", Json::array()}});
		}
		if (tail == "discord-channels" && (request.method == "GET" || request.method == "HEAD")) {
			//Discord 中継は持たない。session_channel_id の無い 200 を返すと Lictor が再試行を続けるので、
			//404 で止める (Lictor の poll_discord_channels は失敗で即座に諦める)
			return error_response(404, "not_found");
		}
		return error_response(404, "not_found");
	} catch (const sessions::BindingConflict&) {
		return error_response(409, "session_binding_conflict");
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("sessions request failed: ") + error.what());
		return error_response(500, "internal_error");
	}
}

} // namespace concordia::http
