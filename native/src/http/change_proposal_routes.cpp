// Domain: http-interface
#include "http/change_proposal_routes.hpp"

#include "dictionary/memories.hpp"
#include "http/admin_guard.hpp"
#include "http/nexus_caller.hpp"
#include "http/staff_routes.hpp"
#include "http/taskflow_routes.hpp"
#include "nexus/visibility.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
namespace body = nexus::body;

namespace {

constexpr std::size_t kSmallBody = 32 * 1024;
constexpr std::size_t kMaxNote = 2000;
constexpr std::int64_t kMaxList = 200;

ServerResponse private_json(int status, const Json& value) {
	auto response = json_response(status, value);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

// ---- Nexus が使う口 ----

ServerResponse receive(const ChangeProposalRouteDeps& deps, const ServerRequest& request, const std::string& site_id) {
	using Status = nexus::ProposalStore::PutResult::Status;
	const auto now = deps.now_ms();
	const auto parsed = nexus::parse_change_proposal(request.body, now);
	if (!parsed.value) return invalid_report(parsed.error);
	const auto put = deps.store->put(site_id, *parsed.value, now, deps.new_id);
	if (put.status == Status::id_reused) return error_response(409, "proposal_id_reused");
	if (put.status == Status::too_many_pending) return error_response(429, "too_many_pending");
	return json_response(200, Json{{"ok", true}, {"id", put.id}, {"state", put.state}, {"duplicate", put.status == Status::duplicate}});
}

ServerResponse base_version(const ChangeProposalRouteDeps& deps, const ServerRequest& request) {
	const auto query = lapilli::url::parse_query(request.query);
	const auto kind = lapilli::url::query_get(query, "kind").value_or("");
	const auto key = lapilli::url::query_get(query, "key").value_or("");
	if (!nexus::is_proposal_kind(kind)) return error_response(400, "invalid_kind");
	if (!nexus::is_proposal_key(key)) return error_response(400, "invalid_key");
	const auto current = deps.dictionary->current(kind, key);
	return json_response(200, Json{{"schemaVersion", 1}, {"kind", kind}, {"key", key}, {"connected", deps.dictionary->supports(kind)}, {"version", current ? Json(current->version) : Json(nullptr)},
								  {"contentSha256", current ? Json(lapilli::crypto::sha256_hex(current->content)) : Json(nullptr)}});
}

ServerResponse results(const ChangeProposalRouteDeps& deps, const std::string& site_id) {
	Json list = Json::array();
	for (const auto& row : deps.store->undelivered(site_id)) list.push_back(nexus::proposal_result_json(row));
	return json_response(200, Json{{"schemaVersion", 1}, {"results", std::move(list)}});
}

ServerResponse ack(const ChangeProposalRouteDeps& deps, const ServerRequest& request, const std::string& site_id) {
	try {
		const auto root = body::parse(request.body, kSmallBody);
		const std::string top = "body";
		body::strict(root, top, {"proposalIds"});
		const auto& ids = body::array(root, top, "proposalIds", nexus::kProposalResultBatch);
		std::vector<std::string> list;
		for (const auto& id : ids) {
			if (!id.is_string() || id.get_ref<const std::string&>().empty() || id.get_ref<const std::string&>().size() > 200) body::fail("body.proposalIds: expected ids");
			list.push_back(id.get<std::string>());
		}
		return json_response(200, Json{{"ok", true}, {"acked", deps.store->ack(site_id, list, deps.now_ms())}});
	} catch (const body::Invalid& invalid) {
		return invalid_report(invalid.message);
	}
}

ServerResponse nexus_side(const ChangeProposalRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& rest) {
	const bool read = rest == "base" || rest == "results";
	if (!read && !rest.empty() && rest != "results/ack") return error_response(404, "not_found");
	if (read ? !is_read(request) : request.method != "POST") return error_response(405, "method_not_allowed");
	auto caller = authenticate_nexus(deps.sites, request, context);
	if (caller.rejection) return std::move(*caller.rejection);
	if (!read && !deps.enabled) return error_response(503, "nexus_proposals_disabled");
	if (!deps.store) return error_response(503, "nexus_proposals_unavailable");
	if (rest == "base") return base_version(deps, request);
	if (rest == "results") return results(deps, *caller.site_id);
	return rest.empty() ? receive(deps, request, *caller.site_id) : ack(deps, request, *caller.site_id);
}

// ---- 人が使う口 ----

//本文の actor と文。名乗った人 (Cernere) がいれば、その人の ID を使う
struct Decision {
	std::string actor;
	std::optional<std::string> text;
};
Decision read_decision(const ServerRequest& request, const RequestContext& context, const char* key, bool needed) {
	const auto root = request.body.empty() ? Json(Json::object()) : body::parse(request.body, kSmallBody);
	const std::string top = "body";
	body::strict(root, top, {"actor", key});
	Decision out;
	const auto actor = body::optional_text(root, top, "actor", 1, 100);
	if (actor && actor->find_first_of("\n\t") != std::string::npos) body::fail("body.actor: must be one line");
	out.actor = context.viewer.user_id ? *context.viewer.user_id : lapilli::text::js_trim(actor.value_or(""));
	if (out.actor.empty()) body::fail("body.actor: required");
	out.text = needed ? std::optional(body::text(root, top, key, 1, kMaxNote)) : body::optional_text(root, top, key, 1, kMaxNote);
	if (out.text && lapilli::text::js_trim(*out.text).empty()) body::fail(std::string("body.") + key + ": must not be blank");
	return out;
}

ServerResponse decide(const ChangeProposalRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& id, bool accept) {
	if (auto rejected = admin_actor_rejection(context.admin_actor)) return std::move(*rejected);
	if (!deps.enabled) return error_response(503, "nexus_proposals_disabled");
	if (accept && !deps.dictionary_write_enabled) return error_response(503, "org_write_disabled");
	try {
		const auto decision = read_decision(request, context, accept ? "note" : "reason", !accept);
		const auto outcome = accept ? deps.review->accept(id, decision.actor, decision.text, deps.now_ms()) : deps.review->reject(id, decision.actor, *decision.text, deps.now_ms());
		return private_json(outcome.status, outcome.body);
	} catch (const body::Invalid& invalid) {
		return invalid_report(invalid.message);
	}
}

ServerResponse list(const ChangeProposalRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto query = lapilli::url::parse_query(request.query);
	const auto state = lapilli::url::query_get(query, "state").value_or("pending");
	const auto kind = lapilli::url::query_get(query, "kind").value_or("");
	if (state != "pending" && state != "accepted" && state != "rejected" && state != "all") return error_response(400, "invalid_state");
	if (!kind.empty() && !nexus::is_proposal_kind(kind)) return error_response(400, "invalid_kind");
	const auto limit = js_number(lapilli::url::query_get(query, "limit").value_or("100"));
	const auto count = limit && std::isfinite(*limit) ? static_cast<std::int64_t>(std::clamp(*limit, 1.0, static_cast<double>(kMaxList))) : 100;
	Json proposals = Json::array();
	for (const auto& row : deps.store->list(nexus::visible_sites(deps.owners, context.viewer), state == "all" ? "" : state, kind, count)) proposals.push_back(deps.review->summary_json(row));
	return private_json(200, Json{{"proposals", std::move(proposals)}});
}

ServerResponse detail(const ChangeProposalRouteDeps& deps, const RequestContext& context, const std::string& id) {
	const auto row = deps.store->find(id);
	const auto sites = nexus::visible_sites(deps.owners, context.viewer);
	//見せてよくない提案は、在ることも知らせない
	if (!row || (sites && std::find(sites->begin(), sites->end(), row->site_id) == sites->end())) return error_response(404, "proposal_not_found");
	return private_json(200, Json{{"proposal", deps.review->detail_json(*row)}});
}

ServerResponse proposals(const ChangeProposalRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	const bool read = is_read(request);
	if (parts.size() > 2 || (parts.size() == 2 && parts[1] != "accept" && parts[1] != "reject")) return error_response(404, "not_found");
	if (parts.size() == 2 ? request.method != "POST" : !read) return error_response(405, "method_not_allowed");
	if (!deps.store) return error_response(503, "nexus_proposals_unavailable");
	if (parts.empty()) return list(deps, request, context);
	return parts.size() == 1 ? detail(deps, context, parts[0]) : decide(deps, request, context, parts[0], parts[1] == "accept");
}

Json memory_json(const Json& row, bool admin) {
	Json out{{"key", row.at("memory_key")}, {"revision", row.at("revision")}, {"version", row.at("version")}, {"content", row.at("content")},
		{"acceptedAt", shared::format_iso_ms(row.at("created_at").get<std::int64_t>())}};
	//誰のメモリだったかは管理者にだけ
	if (admin) {
		out["siteId"] = row.at("site_id");
		out["acceptedBy"] = row.at("actor");
	}
	return out;
}

ServerResponse memories(const ChangeProposalRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	if (parts.size() > 1) return error_response(404, "not_found");
	if (parts.size() == 1 && request.method == "DELETE") {
		if (auto rejected = admin_actor_rejection(context.admin_actor)) return std::move(*rejected);
		if (!deps.memories) return error_response(503, "nexus_proposals_unavailable");
		//取り下げは旗が切でもできる (本人の承諾が無くなった物を残さない)
		return dictionary::remove_memory(*deps.memories, parts[0]) ? json_response(200, Json{{"ok", true}}) : error_response(404, "memory_not_found");
	}
	if (!is_read(request)) return error_response(405, "method_not_allowed");
	if (!context.viewer.user_id) {
		if (auto rejected = viewer_rejection(request, context)) return std::move(*rejected);
	}
	if (!deps.memories) return error_response(503, "nexus_proposals_unavailable");
	const auto rows = parts.empty() ? dictionary::list_memories(*deps.memories) : dictionary::memory_versions(*deps.memories, parts[0]);
	if (rows.empty() && !parts.empty()) return error_response(404, "memory_not_found");
	Json out = Json::array();
	for (const auto& row : rows) out.push_back(memory_json(row, context.viewer.is_admin));
	return private_json(200, Json{{parts.empty() ? "memories" : "versions", std::move(out)}});
}

} // namespace

std::optional<ServerResponse> handle_change_proposals(const ChangeProposalRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto nexus = path_below(request.path, "/v1/nexus/proposals");
	const auto human = path_below(request.path, "/v1/dictionary-proposals");
	const auto memory = path_below(request.path, "/v1/shared-memories");
	if (!nexus && !human && !memory) return std::nullopt;
	if (!deps.org_mode) return json_response(404, Json{{"error", "not_found"}, {"detail", "organization features are not registered in solo mode"}});
	if (nexus) return nexus_side(deps, request, context, *nexus);
	return human ? proposals(deps, request, context, path_segments(*human)) : memories(deps, request, context, path_segments(*memory));
}

} // namespace concordia::http
