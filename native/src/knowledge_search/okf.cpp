// Domain: knowledge-search
#include "knowledge_search/okf.hpp"

#include "http/zod_schema.hpp"
#include "knowledge_search/rank.hpp"
#include "org/store.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::knowledge_search {

using lapilli::text::js_slice;
using lapilli::text::js_trim;

namespace {

constexpr std::size_t kMaxTags = 7;
constexpr std::size_t kMaxRoles = 5;

template <class T>
bool has(const std::vector<T>& list, const T& value) { return std::find(list.begin(), list.end(), value) != list.end(); }

std::vector<std::string> strings(const Json* value) {
	std::vector<std::string> out;
	if (!value || !value->is_array()) return out;
	for (const auto& item : *value) {
		if (item.is_string()) out.push_back(item.get<std::string>());
	}
	return out;
}
const Json* at(const Json& value, const char* key) { return value.contains(key) ? &value.at(key) : nullptr; }

} // namespace

const std::vector<std::string>& okf_types() {
	static const std::vector<std::string> types = {"feature", "setup", "data", "interface", "test", "plan", "article", "note"};
	return types;
}

OkfTags make_okf_tags(OkfTags raw) {
	OkfTags out;
	if (has(okf_types(), raw.type)) out.type = std::move(raw.type);
	out.title = js_slice(js_trim(raw.title), 0, 200);
	if (raw.domain && !raw.domain->empty()) out.domain = normalize_tag(*raw.domain);
	for (const auto& value : raw.tags) {
		if (auto tag = normalize_tag(value); tag && !has(out.tags, *tag)) out.tags.push_back(std::move(*tag));
		if (out.tags.size() >= kMaxTags) break;
	}
	for (const auto& value : raw.roles) {
		auto role = js_trim(value);
		if (out.roles.size() < kMaxRoles && !role.empty() && !has(out.roles, role)) out.roles.push_back(std::move(role));
	}
	return out;
}

Json okf_json(const OkfTags& tags) {
	return Json{{"type", tags.type}, {"title", tags.title}, {"domain", org::or_null(tags.domain)}, {"tags", tags.tags}, {"roles", tags.roles}};
}

std::optional<OkfTags> read_okf(const std::string& json) {
	const auto value = lapilli::json::try_parse(json);
	if (!value || !value->is_object() || !org::text_of(*value, "title")) return std::nullopt;
	return make_okf_tags({org::text_of(*value, "type").value_or(""), *org::text_of(*value, "title"), org::text_of(*value, "domain"), strings(at(*value, "tags")), strings(at(*value, "roles"))});
}

std::optional<Json> embedded_json(const std::string& text) {
	const auto start = text.find('{');
	const auto end = text.rfind('}');
	if (start == std::string::npos || end == std::string::npos || end <= start) return std::nullopt;
	return lapilli::json::try_parse(text.substr(start, end - start + 1));
}

std::optional<OkfTags> parse_llm_okf(const std::string& output, const std::string& title) {
	namespace zod = http::zod;
	static const auto schema = zod::object({{"type", zod::string().optional()}, {"domain", zod::string().nullable().optional()}, {"tags", zod::array(zod::string()).default_value(Json::array())},
		{"roles", zod::array(zod::string()).default_value(Json::array())}});
	const auto json = embedded_json(output);
	if (!json) return std::nullopt;
	const auto parsed = schema.parse(*json);
	if (!parsed.ok()) return std::nullopt;
	const auto& value = *parsed.value;
	auto tags = make_okf_tags({org::text_of(value, "type").value_or(""), title, org::text_of(value, "domain"), strings(at(value, "tags")), strings(at(value, "roles"))});
	if (tags.tags.empty()) return std::nullopt;
	return tags;
}

Json okf_schema() {
	const Json list{{"type", "array"}, {"items", Json{{"type", "string"}}}};
	return Json{{"type", "object"}, {"additionalProperties", false}, {"required", Json::array({"type", "domain", "tags", "roles"})},
		{"properties", Json{{"type", Json{{"type", "string"}, {"enum", okf_types()}}}, {"domain", Json{{"type", "string"}}}, {"tags", list}, {"roles", list}}}};
}

} // namespace concordia::knowledge_search
