// Domain: http-interface
// @spec 無人起動の定義と本人の券
#include "http/proposal_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/staff_routes.hpp"
#include "http/taskflow_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "shared/text.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
using lapilli::text::js_trim;
using proposals::ProposalError;

namespace {

constexpr std::size_t kBodyLimit = 1024 * 1024;
constexpr std::size_t kIntakeLimit = 64 * 1024;
constexpr std::string_view kIntake = "/v1/instructions/desk-requests";

std::optional<std::string> query_value(const ServerRequest& request, std::string_view name) {
	return lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
}
const Json* field(const Json& body, const char* name) {
	const auto it = body.find(name);
	return it == body.end() ? nullptr : &*it;
}
std::optional<double> finite(const std::optional<std::string>& raw) {
	const auto text = js_trim(raw.value_or(""));
	const auto value = text.empty() ? std::nullopt : js_number(text);
	return value && std::isfinite(*value) ? value : std::nullopt;
}

ServerResponse run_response(const proposals::RunOutcome& outcome) {
	if (!outcome.launched) {
		return json_response(502, Json{{"error", outcome.error}, {"proposal", outcome.proposal}, {"launched", false}, {"replayed", outcome.replayed}});
	}
	Json body{{"proposal", outcome.proposal}, {"launched", true}, {"replayed", outcome.replayed}, {"launch_origin", "self"}};
	if (outcome.task_id) body["spawn_id"] = *outcome.task_id;
	return json_response(200, body);
}

std::optional<ServerResponse> launch_proposals(const ProposalRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	auto& service = *deps.service;
	if (parts.empty() && is_read(request)) {
		return answer_proposals(proposals::kProposalUnavailable, [&] {
			proposals::ListQuery query;
			read_proposal_filters(request, query);
			return json_response(200, Json{{"proposals", proposals::list_proposals(service.store(), query)}, {"targets", proposals::launch_targets()},
				{"limit", query.limit}, {"offset", query.offset}});
		});
	}
	if (parts.size() == 1 && parts[0] == "targets" && is_read(request)) return json_response(200, Json{{"targets", proposals::launch_targets()}});
	if (parts.size() != 2 || request.method != "POST") return std::nullopt;
	const auto& id = parts[0];
	const auto not_object = [] { return proposals::invalid_input("request body must be a JSON object"); };
	if (parts[1] == "run") {
		return answer_proposals(proposals::kProposalUnavailable, [&] {
			const auto body = zod::read_body(request, kBodyLimit);
			if (!body.is_object()) throw not_object();
			return run_response(service.run(id, body, proposals::OwnerProof::admin_token));
		});
	}
	if (parts[1] != "dismiss") return std::nullopt;
	return answer_proposals(proposals::kProposalUnavailable, [&] {
		Json body = Json::object();
		if (!js_trim(request.body).empty()) {
			const auto parsed = request.body.size() > kBodyLimit ? std::nullopt : lapilli::json::try_parse(request.body);
			if (!parsed) throw proposals::invalid_input("invalid JSON body");
			if (!parsed->is_object()) throw not_object();
			body = *parsed;
		}
		return json_response(200, Json{{"proposal", service.dismiss(id, field(body, "reason"))}});
	});
}

std::optional<ServerResponse> owner_tickets(const ProposalRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	if (!parts.empty() || !is_read(request)) return std::nullopt;
	return answer_proposals(proposals::kTicketUnavailable, [&] {
		const auto limit = list_limit(query_value(request, "limit"));
		const auto offset = list_offset(query_value(request, "offset"));
		const auto proposal_id = js_trim(query_value(request, "proposal_id").value_or(""));
		const auto tickets = proposals::list_tickets(deps.service->store(), proposal_id.empty() ? std::nullopt : std::optional(proposal_id), limit, offset);
		return json_response(200, Json{{"tickets", tickets}, {"limit", limit}, {"offset", offset}});
	});
}

std::optional<ServerResponse> device_keys(const ProposalRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	const auto answer = [](const std::function<ServerResponse()>& run) { return answer_proposals(proposals::kDeviceKeyUnavailable, run); };
	if (parts.empty() && is_read(request)) return answer([&] { return json_response(200, Json{{"keys", deps.device_keys->list()}}); });
	if (request.method != "POST") return std::nullopt;
	if (parts.empty()) {
		return answer([&] {
			const auto body = zod::read_body(request, kBodyLimit);
			if (!body.is_object()) throw ProposalError(400, Json{{"error", "invalid_owner_device_key_input"}, {"message", "request body must be a JSON object"}});
			const auto issued = deps.device_keys->issue(field(body, "name"));
			return json_response(201, Json{{"key", issued.key}, {"device_key", issued.plaintext}});
		});
	}
	if (parts.size() != 2 || parts[1] != "revoke") return std::nullopt;
	return answer([&] { return json_response(200, Json{{"key", deps.device_keys->revoke(parts[0])}}); });
}

const zod::Type& intake_schema() {
	const auto clean = [](const Json& value) { return !proposals::has_control_char(value.get<std::string>()); };
	const auto text = [](std::size_t max) { return zod::string().trim().min(1).max(max); };
	static const zod::Type kSchema = zod::object({{"request_id", text(100).refine(clean, "Invalid input")}, {"project", text(100).refine(clean, "Invalid input").optional()},
		{"title", text(400).optional()}, {"body", text(32000)}, {"agent", text(64).optional()}, {"issuer", text(64).optional()},
		{"provider", zod::enumeration({"claude", "codex"}).optional()}, {"session_id", text(200).refine(clean, "Invalid input").optional()}}).strict();
	return kSchema;
}

//本文が何を名乗っていても、持ち主の確認待ちの提案を 1 件作るだけ
ServerResponse agent_intake(const ProposalRouteDeps& deps, const ServerRequest& request, bool assistant) {
	const auto raw = request.body.size() > kIntakeLimit ? std::nullopt : lapilli::json::try_parse(request.body);
	if (!raw) return json_response(400, Json{{"error", Json{{"code", "invalid_body"}, {"message", "本文は Content-Type: application/json の JSON オブジェクトで送ってください"}}}});
	const auto parsed = intake_schema().parse(*raw);
	if (!parsed.ok()) return error_response(400, "invalid_desk_request");
	const auto& input = *parsed.value;
	static const std::vector<std::string> kIssuers = {"dots", "duet", "muse", "grok", "gemini"};
	const auto agent = org::text_of(input, "agent");
	const auto issuer = org::text_of(input, "issuer");
	for (const auto& name : {agent, issuer}) {
		if (name && !proposals::contains(kIssuers, *name)) return error_response(400, "unknown_issuer");
	}
	if (agent && issuer && *agent != *issuer) return error_response(400, "conflicting_issuer");
	//Cc は管制セッションを持たないので、セッションを名乗る依頼は受けない
	if (input.contains("session_id")) return error_response(403, "control_session_required");
	return answer_proposals(proposals::kProposalUnavailable, [&] {
		proposals::Draft draft;
		draft.kind = "agent-request";
		const auto request_id = input.at("request_id").get<std::string>();
		draft.source_key = "agent-request:" + lapilli::crypto::sha256_hex(request_id);
		draft.project = org::text_of(input, "project");
		draft.body = input.at("body").get<std::string>();
		if (const auto title = org::text_of(input, "title")) draft.title = *title;
		else {
			for (const auto& line : lapilli::text::split(draft.body, '\n')) {
				if (draft.title = shared::clip_text(line, 120); !draft.title.empty()) break;
			}
		}
		draft.origin_ref = request_id;
		draft.issuer = assistant ? std::optional<std::string>(kAssistantName) : issuer ? issuer : agent ? agent : std::optional<std::string>("dots");
		const auto [row, created] = deps.service->create(draft);
		Json shown = Json::object();
		for (const char* name : {"id", "kind", "state", "project", "title", "issuer", "source_key"}) shown[name] = row.at(name);
		return json_response(created ? 202 : 200, Json{{"proposal_id", row.at("id")}, {"request_id", row.at("id")}, {"kind", row.at("kind")}, {"state", row.at("state")},
			{"issuer", row.at("issuer")}, {"duplicate", !created}, {"launched", false}, {"status", "pending_owner_approval"},
			{"message", "受け付けました。持ち主の確認待ちです。"}, {"proposal", shown}});
	});
}

using Handler = std::optional<ServerResponse> (*)(const ProposalRouteDeps&, const ServerRequest&, const std::vector<std::string>&);

} // namespace

std::int64_t list_limit(const std::optional<std::string>& raw) {
	const auto value = finite(raw);
	return value ? static_cast<std::int64_t>(std::clamp(std::trunc(*value), 1.0, 500.0)) : 200;
}
std::int64_t list_offset(const std::optional<std::string>& raw) {
	const auto value = finite(raw);
	return value ? static_cast<std::int64_t>(std::clamp(std::trunc(*value), 0.0, 9e15)) : 0;
}

void read_proposal_filters(const ServerRequest& request, proposals::ListQuery& query) {
	query.limit = list_limit(query_value(request, "limit"));
	query.offset = list_offset(query_value(request, "offset"));
	const auto pick = [&](const char* name, const std::vector<std::string>& known, std::optional<std::string>& out) {
		const auto value = js_trim(query_value(request, name).value_or(""));
		if (value.empty()) return;
		if (!proposals::contains(known, value)) throw proposals::invalid_input(std::string("unknown ") + name + ": " + value);
		out = value;
	};
	pick("state", proposals::states(), query.state);
	pick("kind", proposals::kinds(), query.kind);
}

bool is_direct_loopback(const ServerRequest& request, const RequestContext& context) {
	if (context.assistant) return false;	//Cc の AI は、同じ機械の中から来たことにしない
	if (context.client) return true;	//tailnet からも来る。通るのは操作の一覧にある物だけ
	if (context.web_identity) return false;
	for (const char* name : {"cf-ray", "cf-connecting-ip", "cf-access-jwt-assertion", "forwarded", "x-forwarded-for", "x-forwarded-host", "x-forwarded-proto", "x-real-ip"}) {
		if (request.header(name)) return false;
	}
	return is_local_admin(request, context);
}

ServerResponse answer_proposals(std::string_view unavailable, const std::function<ServerResponse()>& run) {
	ServerResponse response;
	try {
		response = run();
	} catch (const ProposalError& error) {
		response = json_response(error.status(), error.body());
	} catch (const std::exception&) {
		response = error_response(503, unavailable);
	}
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

std::optional<ServerResponse> handle_proposals(const ProposalRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto refused = [&](std::string_view unavailable) -> std::optional<ServerResponse> {
		if (!deps.service || !deps.device_keys) return error_response(503, unavailable);
		if (!is_read(request) && !deps.write_enabled) return error_response(503, "launch_proposals_disabled");
		return std::nullopt;
	};
	if (request.path == kIntake && request.method == "POST") {
		//Cc の AI は loopback の信用ではなく、操作の一覧を通った印で出す。どちらも持ち主の承認を待つ提案が 1 件できるだけ
		if (!context.assistant && !is_direct_loopback(request, context)) return error_response(403, "loopback_required");
		if (auto response = refused(proposals::kProposalUnavailable)) return response;
		return agent_intake(deps, request, context.assistant.has_value());
	}
	struct Root {
		std::string_view path;
		std::string_view unavailable;
		Handler handler;
	};
	static constexpr Root kRoots[] = {{"/v1/launch-proposals", proposals::kProposalUnavailable, launch_proposals}, {"/v1/owner-tickets", proposals::kTicketUnavailable, owner_tickets},
		{"/v1/owner-device-keys", proposals::kDeviceKeyUnavailable, device_keys}};
	for (const auto& root : kRoots) {
		const auto rest = path_below(request.path, root.path);
		if (!rest) continue;
		//提案の一覧は、操作の一覧を通ったクライアントの鍵でも読める。Cc の AI は、話している本人が読めるときだけ
		const bool client_read = (context.client || (context.assistant && context.assistant->reads_with_token)) && is_read(request);
		if (auto response = client_read ? std::nullopt : admin_actor_rejection(context.admin_actor)) return response;
		if (auto response = refused(root.unavailable)) return response;
		auto response = root.handler(deps, request, path_segments(*rest));
		return response ? std::move(response) : error_response(404, "not_found");
	}
	return std::nullopt;
}

} // namespace concordia::http
