// Domain: http-interface
// @spec Cc の組織の辞書を Nexus が受け取る約束 (v1) / 6. Cc の側 (管理)
#include "http/sharing_routes.hpp"

#include "dictionary/secret_scan.hpp"
#include "dictionary/sharing.hpp"
#include "http/admin_guard.hpp"
#include "http/sharing_schema.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <charconv>
#include <map>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace sharing {

std::optional<std::string> query_value(const ServerRequest& request, std::string_view name) {
	return lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
}

std::optional<ServerResponse> secret_rejection(const Json& value) {
	const auto found = dictionary::find_secret(value);
	if (!found) return std::nullopt;
	return json_response(400, Json{{"error", "secret_in_content"}, {"detail", Json{{"reason", found->reason}, {"line", found->line}}}});
}

void sync_now(const SharingRouteDeps& deps, const std::string& actor) {
	if (deps.write_enabled) dictionary::sync_shared(*deps.store, {deps.clock.now_ms(), actor, {}});
}

namespace {

//書いた人。管理トークンだけのときは admin
std::string actor_of(const RequestContext& context) { return context.viewer.user_id.value_or("admin"); }

Json row_json(Json row) {
	row["executable"] = row.at("executable") == 1;
	row["removed"] = row.at("removed") == 1;
	row["meta"] = lapilli::json::try_parse(row.at("meta").get<std::string>()).value_or(Json::object());
	if (row.contains("content") && dictionary::is_json_kind(row.at("kind").get<std::string>()) && row.at("removed") == Json(false)) {
		row["parsed"] = lapilli::json::try_parse(row.at("content").get<std::string>()).value_or(Json(nullptr));
	}
	const auto place = dictionary::edit_place(row.at("kind").get<std::string>(), row.at("name").get<std::string>());
	row["edit_at"] = place ? *place : "/v1/dictionary/" + row.at("kind").get<std::string>() + "/" + row.at("name").get<std::string>();
	return row;
}

ServerResponse refused(const dictionary::ShareResult& result, const std::string& kind, const std::string& name) {
	if (result.error == "edit_elsewhere") {
		return json_response(409, Json{{"error", result.error}, {"edit_at", dictionary::edit_place(kind, name).value_or("")}});
	}
	if (result.error == "version_conflict") {
		return json_response(409, Json{{"error", result.error}, {"current", result.row.is_null() ? Json(nullptr) : row_json(result.row)}});
	}
	return error_response(result.error == "already_removed" ? 409 : 404, result.error);
}

ServerResponse list_items(const SharingRouteDeps& deps, const ServerRequest& request) {
	dictionary::ListQuery query;
	query.kind = query_value(request, "kind");
	query.include_removed = query_value(request, "include_removed") == "1";
	if (query.kind && !dictionary::is_share_kind(*query.kind)) return json_response(400, Json{{"error", "unknown_kind"}, {"kinds", dictionary::share_kinds()}});
	Json withheld = Json::array();
	if (deps.write_enabled) {
		for (const auto& item : dictionary::sync_shared(*deps.store, {deps.clock.now_ms(), "sync", "別の口の編集"})) {
			withheld.push_back(Json{{"kind", item.kind}, {"name", item.name}, {"reason", item.reason}});
		}
	}
	//物ごとの、拠点の数 (最新・古い版・断った)
	std::map<std::pair<std::string, std::string>, std::map<std::string, int>> counts;
	for (const auto& state : dictionary::install_states(*deps.store, {})) {
		++counts[{state.at("kind").get<std::string>(), state.at("name").get<std::string>()}][state.at("state").get<std::string>()];
	}
	Json items = Json::array();
	for (auto& row : dictionary::list_shared(*deps.store, query)) {
		auto& count = counts[{row.at("kind").get<std::string>(), row.at("name").get<std::string>()}];
		auto item = row_json(std::move(row));
		Json installs = Json::object();
		for (const char* state : {"current", "outdated", "orphaned", "declined", "removed"}) installs[state] = count[state];
		item["installs"] = std::move(installs);
		items.push_back(std::move(item));
	}
	return json_response(200, Json{{"kinds", dictionary::share_kinds()}, {"items", std::move(items)}, {"withheld", std::move(withheld)}});
}

ServerResponse list_installs(const SharingRouteDeps& deps, const ServerRequest& request) {
	Json sites = Json::array();
	std::map<std::string, Json> names;
	if (deps.sites) {
		for (const auto& site : deps.sites->list()) names[site.site_id] = Json{{"name", site.name ? Json(*site.name) : Json(nullptr)}, {"status", site.status}};
	}
	const auto states = dictionary::install_states(*deps.store, {query_value(request, "site_id"), query_value(request, "kind"), query_value(request, "name")});
	for (const auto& state : states) {
		const auto id = state.at("site_id").get<std::string>();
		if (sites.empty() || sites.back().at("site_id") != Json(id)) {
			const auto known = names.find(id);
			sites.push_back(Json{{"site_id", id}, {"name", known == names.end() ? Json(nullptr) : known->second.at("name")},
				{"status", known == names.end() ? Json("unknown") : known->second.at("status")}, {"items", Json::array()}});
		}
		auto item = state;
		item.erase("site_id");
		sites.back()["items"].push_back(std::move(item));
	}
	//まだ何も返していない拠点 (絞り込んでいないときだけ)
	Json silent = Json::array();
	if (request.query.empty()) {
		for (const auto& [id, site] : names) {
			const bool answered = std::any_of(sites.begin(), sites.end(), [&](const Json& entry) { return entry.at("site_id") == Json(id); });
			if (!answered && site.at("status") == Json("active")) silent.push_back(Json{{"site_id", id}, {"name", site.at("name")}});
		}
	}
	return json_response(200, Json{{"sites", std::move(sites)}, {"no_reply", std::move(silent)}});
}

std::optional<ServerResponse> dictionary_items(const SharingRouteDeps& deps, const ServerRequest& request, const Parts& parts, const std::string& actor) {
	const bool read = is_read(request);
	if (parts.empty()) return read ? std::optional(list_items(deps, request)) : std::nullopt;
	if (parts.size() == 1 && parts[0] == "installs" && read) return list_installs(deps, request);
	if (!dictionary::is_share_kind(parts[0])) return json_response(404, Json{{"error", "unknown_kind"}, {"kinds", dictionary::share_kinds()}});
	if (parts.size() < 2) return std::nullopt;
	auto& store = *deps.store;
	const auto& kind = parts[0];
	const auto& name = parts[1];
	const auto saved = [&](const dictionary::ShareResult& result, int status) {
		return result.ok() ? json_response(status, Json{{"item", row_json(result.row)}}) : refused(result, kind, name);
	};
	if (read) {
		if (parts.size() == 2) {
			sync_now(deps, "sync");
			const auto row = dictionary::find_shared(store, kind, name);
			if (!row) return error_response(404, "not_found");
			Json versions = Json::array();
			for (auto& version : dictionary::shared_versions(store, kind, name)) versions.push_back(row_json(std::move(version)));
			return json_response(200, Json{{"item", row_json(*row)}, {"versions", std::move(versions)}});
		}
		if (parts.size() != 4 || parts[2] != "versions") return std::nullopt;
		std::int64_t number = 0;
		const auto parsed = std::from_chars(parts[3].data(), parts[3].data() + parts[3].size(), number);
		if (parsed.ec != std::errc() || parsed.ptr != parts[3].data() + parts[3].size() || number < 1) return error_response(400, "invalid_version");
		const auto row = dictionary::find_shared_version(store, kind, name, number);
		return row ? json_response(200, Json{{"item", row_json(*row)}}) : error_response(404, "version_not_found");
	}
	const auto change = [&](const std::string& note) { return dictionary::Change{deps.clock.now_ms(), actor, note}; };
	if (request.method == "PUT" && parts.size() == 2) {
		if (dictionary::edit_place(kind, name)) return refused({nullptr, "edit_elsewhere"}, kind, name);
		if (!is_share_name(kind, name)) return error_response(400, "invalid_name");
		auto input = read_draft(request, kind, name);
		if (input.rejection) return std::move(input.rejection);
		return saved(dictionary::publish_shared(store, input.draft, input.expected_version, change(input.note)), input.expected_version == 0 ? 201 : 200);
	}
	if (request.method == "DELETE" && parts.size() == 2) {
		auto input = read_step(request, false);
		if (input.rejection) return std::move(input.rejection);
		return saved(dictionary::remove_shared(store, kind, name, input.expected_version, change(input.note)), 200);
	}
	if (request.method != "POST" || parts.size() != 3 || parts[2] != "restore") return std::nullopt;
	auto input = read_step(request, true);
	if (input.rejection) return std::move(input.rejection);
	const auto note = "版 " + std::to_string(input.version) + " に戻す" + (input.note.empty() ? "" : ": " + input.note);
	return saved(dictionary::restore_shared(store, kind, name, input.version, input.expected_version, change(note)), 200);
}

} // namespace

} // namespace sharing

std::optional<ServerResponse> handle_sharing(const SharingRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	using Handler = std::optional<ServerResponse> (*)(const SharingRouteDeps&, const ServerRequest&, const sharing::Parts&);
	static constexpr std::pair<std::string_view, Handler> kRoots[] = {{"/v1/admin/inject-manuals", sharing::inject_manuals}, {"/v1/admin/inject-sources", sharing::inject_sources},
		{"/v1/use-cases", sharing::use_cases}, {"/v1/setup", sharing::setup}, {"/v1/developer-tools", sharing::developer_tools}, {"/v1/library", sharing::library},
		{"/v1/dictionary", nullptr}};
	for (const auto& [root, handler] : kRoots) {
		const auto rest = path_below(request.path, root);
		if (!rest) continue;
		if (!deps.org_mode) return json_response(404, Json{{"error", "not_found"}, {"detail", "organization features are not registered in solo mode"}});
		if (auto refused = admin_rejection(request, context)) return refused;
		if (!deps.store) return error_response(503, "dictionary_unavailable");
		if (!is_read(request) && !deps.write_enabled) return error_response(503, "org_write_disabled");
		const auto parts = path_segments(*rest);
		auto answer = handler ? handler(deps, request, parts) : sharing::dictionary_items(deps, request, parts, sharing::actor_of(context));
		if (answer || handler) return answer;	//写していない口は後ろの理由付き 404 へ
		return error_response(404, "not_found");
	}
	return std::nullopt;
}

} // namespace concordia::http
