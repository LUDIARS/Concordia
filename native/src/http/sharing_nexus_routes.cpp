// Domain: http-interface
// 本人の Nexus が辞書を取りに来る口と、入れた・断ったの返事を受ける口。説明は sharing_routes.hpp、約束は spec/feature/nexus-cc-dictionary.md。
#include "dictionary/sharing.hpp"
#include "http/admin_guard.hpp"
#include "http/nexus_caller.hpp"
#include "http/sharing_routes.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <charconv>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kReportBodyLimit = 256 * 1024;
constexpr std::size_t kReportItems = 200;
constexpr std::size_t kReasonMax = 500;
constexpr std::int64_t kFutureMs = 60 * 60 * 1000;

Json item_json(const Json& row) {
	return Json{{"kind", row.at("kind")}, {"name", row.at("name")}, {"version", row.at("version")}, {"sha256", row.at("sha256")}, {"sizeBytes", row.at("size_bytes")},
		{"title", row.at("title")}, {"summary", row.at("summary")}, {"executable", row.at("executable") == 1}, {"removed", row.at("removed") == 1},
		{"origin", row.at("origin")}, {"note", row.at("note")}, {"updatedAt", shared::format_iso_ms(row.at("created_at").get<std::int64_t>())},
		{"meta", lapilli::json::try_parse(row.at("meta").get<std::string>()).value_or(Json::object())}};
}

ServerResponse private_json(int status, const Json& body) {
	auto response = json_response(status, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

ServerResponse show_manifest(const SharingRouteDeps& deps, const ServerRequest& request) {
	sharing::sync_now(deps, "sync");
	const auto since = sharing::query_value(request, "since");
	const auto found = dictionary::manifest(*deps.store, since && !since->empty() ? since : std::nullopt);
	Json items = Json::array();
	for (const auto& row : found.rows) items.push_back(item_json(row));
	return private_json(200, Json{{"schemaVersion", 1}, {"cursor", found.cursor}, {"complete", found.complete}, {"items", std::move(items)}});
}

ServerResponse show_content(const SharingRouteDeps& deps, const std::string& kind, const std::string& name, const std::string& version) {
	std::int64_t number = 0;
	const auto parsed = std::from_chars(version.data(), version.data() + version.size(), number);
	if (parsed.ec != std::errc() || parsed.ptr != version.data() + version.size() || number < 1) return error_response(400, "invalid_version");
	const auto latest = dictionary::find_shared(*deps.store, kind, name);
	if (!latest) return error_response(404, "not_found");
	//消した物は、前の版も渡さない (消した理由が中身にあるかもしれない)
	if (latest->at("removed") == 1) return error_response(410, "removed");
	const auto row = dictionary::find_shared_version(*deps.store, kind, name, number);
	if (!row || row->at("removed") == 1) return error_response(404, "version_not_found");
	auto item = item_json(*row);
	item["contentType"] = dictionary::is_json_kind(kind) ? "application/json" : "text/markdown";
	item["content"] = row->at("content");
	return private_json(200, Json{{"schemaVersion", 1}, {"item", std::move(item)}});
}

// ---- 返事 ----

struct Broken {
	std::string detail;
};

std::string text_field(const Json& item, const std::string& at, const char* key, std::size_t max) {
	const auto it = item.find(key);
	if (it == item.end()) throw Broken{at + "." + key + ": required"};
	if (!it->is_string() || it->get_ref<const std::string&>().empty() || it->get_ref<const std::string&>().size() > max) throw Broken{at + "." + key + ": expected text up to " + std::to_string(max) + " bytes"};
	return it->get<std::string>();
}

void only_keys(const Json& object, const std::string& at, std::initializer_list<std::string_view> keys) {
	if (!object.is_object()) throw Broken{at + ": expected object"};
	for (const auto& [key, value] : object.items()) {
		(void)value;
		if (std::find(keys.begin(), keys.end(), key) == keys.end()) throw Broken{at + "." + key + ": unknown key"};
	}
}

std::vector<dictionary::InstallReport> parse_report(const std::string& body, std::int64_t now) {
	if (body.size() > kReportBodyLimit) throw Broken{"body: too large"};
	const auto parsed = lapilli::json::try_parse(body);
	if (!parsed) throw Broken{"body: invalid JSON"};
	only_keys(*parsed, "body", {"schemaVersion", "installs"});
	if (parsed->value("schemaVersion", Json(nullptr)) != Json(1)) throw Broken{"body.schemaVersion: expected 1"};
	const auto list = parsed->find("installs");
	if (list == parsed->end() || !list->is_array()) throw Broken{"body.installs: expected array"};
	if (list->size() > kReportItems) throw Broken{"body.installs: at most " + std::to_string(kReportItems) + " items"};
	std::vector<dictionary::InstallReport> out;
	for (std::size_t i = 0; i < list->size(); ++i) {
		const auto at = "body.installs." + std::to_string(i);
		const auto& item = (*list)[i];
		only_keys(item, at, {"kind", "name", "version", "sha256", "decision", "decidedAt", "reason"});
		dictionary::InstallReport report;
		report.kind = text_field(item, at, "kind", 20);
		report.name = text_field(item, at, "name", 200);
		const auto version = item.find("version");
		if (version == item.end() || !version->is_number_integer() || version->get<std::int64_t>() < 1) throw Broken{at + ".version: expected positive integer"};
		report.version = version->get<std::int64_t>();
		report.sha256 = text_field(item, at, "sha256", 64);
		report.decision = text_field(item, at, "decision", 20);
		if (report.decision != "installed" && report.decision != "declined" && report.decision != "removed") throw Broken{at + ".decision: expected installed, declined or removed"};
		const auto decided = shared::parse_iso_ms(text_field(item, at, "decidedAt", 40));
		if (!decided) throw Broken{at + ".decidedAt: expected ISO 8601 time with offset"};
		if (*decided > now + kFutureMs) throw Broken{at + ".decidedAt: in the future"};
		report.decided_at = *decided;
		if (const auto reason = item.find("reason"); reason != item.end() && !reason->is_null()) {
			if (!reason->is_string() || lapilli::text::js_length(reason->get<std::string>()) > kReasonMax) throw Broken{at + ".reason: at most " + std::to_string(kReasonMax) + " characters"};
			report.reason = reason->get<std::string>();
		}
		out.push_back(std::move(report));
	}
	return out;
}

ServerResponse receive_installs(const SharingRouteDeps& deps, const ServerRequest& request, const std::string& site_id) {
	if (!deps.write_enabled) return error_response(503, "org_write_disabled");
	const auto now = deps.clock.now_ms();
	try {
		const auto outcome = dictionary::apply_installs(*deps.store, site_id, parse_report(request.body, now), now);
		Json rejected = Json::array();
		for (const auto& [index, reason] : outcome.rejected) rejected.push_back(Json{{"index", index}, {"error", reason}});
		return json_response(200, Json{{"ok", true}, {"accepted", outcome.accepted}, {"ignored", outcome.ignored}, {"rejected", std::move(rejected)}});
	} catch (const Broken& broken) {
		return invalid_report(broken.detail);
	}
}

} // namespace

std::optional<ServerResponse> handle_nexus_dictionary(const SharingRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, "/v1/nexus/dictionary");
	if (!rest) return std::nullopt;
	if (!deps.org_mode) return json_response(404, Json{{"error", "not_found"}, {"detail", "organization features are not registered in solo mode"}});
	auto caller = authenticate_nexus(deps.sites, request, context);
	if (caller.rejection) return std::move(caller.rejection);
	if (!deps.store) return error_response(503, "dictionary_unavailable");
	const auto parts = path_segments(*rest);
	if (parts.size() == 1 && parts[0] == "installs") {
		return request.method == "POST" ? receive_installs(deps, request, *caller.site_id) : error_response(405, "method_not_allowed");
	}
	if (!parts.empty() && parts.size() != 3) return error_response(404, "not_found");
	if (!is_read(request)) return error_response(405, "method_not_allowed");
	return parts.empty() ? show_manifest(deps, request) : show_content(deps, parts[0], parts[1], parts[2]);
}

} // namespace concordia::http
