// Domain: http-interface
// zod (v3) の既定の検査と文言の写し (TS 版の API が invalid_body で返す detail = flatten() の形)。
// /v1/staff と /v1/federation が使う。
#pragma once
#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace concordia::http::zod {

using lapilli::json::Json;

//zod の received の型名
std::string zod_type(const Json& value);

//issues を集め、{"error":"invalid_body","detail":{formErrors, fieldErrors}} の 400 にする
struct Issues {
	std::vector<std::string> form;
	std::vector<std::pair<std::string, std::vector<std::string>>> fields;

	void field(const std::string& name, std::string message);
	[[nodiscard]] bool empty() const { return form.empty() && fields.empty(); }
	[[nodiscard]] lapilli::http::ServerResponse response() const;
};

//UTF-16 の長さ (zod の length は JS の string.length)
std::size_t js_length(std::string_view text);
//String#trim (ASCII の空白と NBSP・全角空白など主なもの)
std::string js_trim(std::string_view text);

//z.string()[.trim()].min/max。通れば値を返す
std::optional<std::string> check_string(const Json& body, const std::string& name, bool required, bool trim,
	std::optional<std::size_t> min, std::size_t max, Issues& issues);

//z.enum([...])。expected は "'a' | 'b'" の形
template <class Parse>
auto check_enum(const Json& body, const std::string& name, bool required, std::string_view expected, Parse parse, Issues& issues)
	-> decltype(parse(std::string_view())) {
	const auto it = body.find(name);
	if (it == body.end()) {
		if (required) issues.field(name, "Required");
		return std::nullopt;
	}
	if (!it->is_string()) {
		issues.field(name, "Expected " + std::string(expected) + ", received " + zod_type(*it));
		return std::nullopt;
	}
	const auto text = it->get<std::string>();
	auto parsed = parse(text);
	if (!parsed) issues.field(name, "Invalid enum value. Expected " + std::string(expected) + ", received '" + text + "'");
	return parsed;
}

//c.req.json().catch(() => null)。limit を超える本文も null
Json read_body(const lapilli::http::ServerRequest& request, std::size_t limit);

} // namespace concordia::http::zod
