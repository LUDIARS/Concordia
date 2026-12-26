// Domain: http-interface
// /v1/inbox を空で返す口 (P8)。説明は inbox_routes.hpp。
#include "http/inbox_routes.hpp"

#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

namespace concordia::http {

namespace {

using lapilli::http::ServerResponse;
using lapilli::json::Json;

ServerResponse json(int status, const Json& body) { return ServerResponse::json(status, lapilli::json::stringify(body)); }

//JS の trim の空白 (ASCII の空白と NBSP・BOM・行区切りなど。client_id は ASCII のことが大半なので主なものを見る)
bool js_space_at(std::string_view text, std::size_t i, std::size_t& width) {
	const auto c = static_cast<unsigned char>(text[i]);
	width = 1;
	if (c == ' ' || (c >= 0x09 && c <= 0x0D)) return true;
	const auto rest = text.substr(i);
	for (const std::string_view mark : {std::string_view("\xC2\xA0"), std::string_view("\xEF\xBB\xBF"), std::string_view("\xE2\x80\xA8"),
			 std::string_view("\xE2\x80\xA9"), std::string_view("\xE3\x80\x80")}) {
		if (rest.rfind(mark, 0) == 0) {
			width = mark.size();
			return true;
		}
	}
	return false;
}

std::size_t utf16_units(std::string_view text) {
	std::size_t units = 0;
	for (const char c : text) {
		const auto byte = static_cast<unsigned char>(c);
		if ((byte & 0xC0) != 0x80) units += 1;
		if (byte >= 0xF0) units += 1;
	}
	return units;
}

//TS 版 ClientIdSchema: trim の後 1〜128、制御文字なし
bool valid_client_id(std::string_view raw) {
	std::size_t begin = 0;
	std::size_t end = raw.size();
	std::size_t width = 0;
	while (begin < end && js_space_at(raw, begin, width)) begin += width;
	while (end > begin) {
		std::size_t back = end - 1;
		while (back > begin && (static_cast<unsigned char>(raw[back]) & 0xC0) == 0x80) --back;
		if (!js_space_at(raw, back, width) || back + width != end) break;
		end = back;
	}
	const auto value = raw.substr(begin, end - begin);
	const auto units = utf16_units(value);
	if (units < 1 || units > 128) return false;
	for (const char c : value) {
		const auto byte = static_cast<unsigned char>(c);
		if (byte < 0x20 || byte == 0x7F) return false;
	}
	return true;
}

} // namespace

std::optional<ServerResponse> handle_inbox(const lapilli::http::ServerRequest& request) {
	const std::string_view path = request.path;
	if (path != "/v1/inbox" && path.rfind("/v1/inbox/", 0) != 0) return std::nullopt;
	if (path == "/v1/inbox") {
		if (request.method != "GET" && request.method != "HEAD") return json(404, Json{{"error", "not_found"}});
		const auto client_id = lapilli::url::query_get(lapilli::url::parse_query(request.query), "client_id");
		if (client_id && !valid_client_id(*client_id)) return json(400, Json{{"error", "invalid client_id (query)"}});
		auto response = json(200, Json{{"count", 0}, {"active_count", 0}, {"items", Json::array()}});
		lapilli::http::set_header(response.headers, "cache-control", "no-store");
		return response;
	}
	const auto rest = path.substr(std::string_view("/v1/inbox/").size());
	const auto slash = rest.find('/');
	const auto action = slash == std::string_view::npos ? std::string_view() : rest.substr(slash + 1);
	if (request.method == "POST" && slash != 0 && (action == "read" || action == "snooze")) {
		return json(503, Json{{"error", "inbox item state is not available"}});
	}
	return json(404, Json{{"error", "not_found"}});
}

} // namespace concordia::http
