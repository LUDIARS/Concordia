// Domain: declarative-ui
// @implements SPEC-CC-DECLARATIVE-UI-SITE
#include "declarative_ui/site.hpp"

#include "declarative_ui/assets.hpp"
#include "declarative_ui/operations.hpp"
#include "http/admin_guard.hpp"

namespace concordia::declarative_ui {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::string_view kRoot = "/ui";
constexpr std::string_view kPort = "/ui/v1/";
constexpr const char* kPolicy = "default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'";

} // namespace

Site::Site(Service::Options options) : service_(std::move(options)) {
	constexpr const char* kScript = "text/javascript; charset=utf-8";
	constexpr const char* kJson = "application/json; charset=utf-8";
	files_["/ui"] = {"text/html; charset=utf-8", assets::page_html()};
	files_["/ui/page.js"] = {kScript, assets::page_script()};
	files_["/ui/declaration.js"] = {kScript, assets::declaration_script()};
	files_["/ui/screen.js"] = {kScript, assets::screen_script()};
	files_["/ui/cc-front.js"] = {kScript, assets::front_script()};
	files_["/ui/screen.css"] = {"text/css; charset=utf-8", assets::screen_style()};
	files_["/ui/cc.css"] = {"text/css; charset=utf-8", assets::own_style()};
	files_["/ui/draws.js"] = {kScript, assets::draws_script()};
	files_["/ui/planned.json"] = {kJson, assets::planned_operations()};
	files_["/ui/declarations.json"] = {kJson, assets::declarations()};
	files_["/ui/operations.json"] = {kJson, lapilli::json::stringify(operations_document())};
}

bool Site::owns(std::string_view path) { return path == kRoot || (path.starts_with(kRoot) && path[kRoot.size()] == '/'); }

ServerResponse Site::handle(const ServerRequest& request, const http::RequestContext& context) {
	if (request.path.starts_with(kPort)) {
		if (request.method != "POST") return http::error_response(405, "method_not_allowed");
		const auto answer = service_.handle(request.path.substr(kPort.size()), request, context);
		auto out = http::json_response(answer.status, answer.body);
		lapilli::http::set_header(out.headers, "cache-control", "private, no-store");
		lapilli::http::set_header(out.headers, "x-content-type-options", "nosniff");
		if (answer.status == 429) lapilli::http::set_header(out.headers, "retry-after", "1");
		return out;
	}
	if (!http::is_read(request)) return http::error_response(405, "method_not_allowed");
	const auto file = files_.find(request.path == "/ui/" ? kRoot : std::string_view(request.path));
	if (file == files_.end()) return http::error_response(404, "not_found");
	auto out = ServerResponse::text(200, file->second.body, file->second.type);
	for (const auto& [name, value] : std::initializer_list<std::pair<const char*, const char*>>{{"cache-control", "no-cache"}, {"content-security-policy", kPolicy}, {"x-content-type-options", "nosniff"}, {"referrer-policy", "same-origin"}})
		lapilli::http::set_header(out.headers, name, value);
	return out;
}

} // namespace concordia::declarative_ui
