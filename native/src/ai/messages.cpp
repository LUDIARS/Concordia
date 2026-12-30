// Domain: org-key-budget
#include "ai/messages.hpp"

#include <algorithm>
#include <set>

namespace concordia::ai {
namespace {

std::string string_at(const Json& value, const char* key) {
	if (!value.is_object()) return {};
	const auto found = value.find(key);
	return found != value.end() && found->is_string() ? found->get<std::string>() : std::string();
}
const Json* object_at(const Json& value, const char* key) {
	if (!value.is_object()) return nullptr;
	const auto found = value.find(key);
	return found != value.end() && found->is_object() ? &*found : nullptr;
}

//無ければ 0、壊れていれば -1
std::int64_t count_at(const Json* value, const char* key) {
	if (!value) return 0;
	const auto found = value->find(key);
	if (found == value->end() || found->is_null()) return 0;
	return found->is_number_integer() && found->get<std::int64_t>() >= 0 ? found->get<std::int64_t>() : -1;
}

std::optional<Usage> usage_of(const Json& body) {
	const auto* usage = object_at(body, "usage");
	if (!usage || !usage->contains("input_tokens") || !usage->contains("output_tokens")) return std::nullopt;
	const auto* creation = object_at(*usage, "cache_creation");
	const auto* server = object_at(*usage, "server_tool_use");
	const auto written = count_at(usage, "cache_creation_input_tokens");
	const auto hour = count_at(creation, "ephemeral_1h_input_tokens");
	Usage out{count_at(usage, "input_tokens"), count_at(usage, "cache_read_input_tokens"), 0, 0, count_at(usage, "output_tokens"), count_at(server, "web_search_requests"),
		count_at(server, "web_fetch_requests")};
	if (std::min({out.input, out.cache_read, written, hour, out.output, out.web_search, out.web_fetch}) < 0) return std::nullopt;
	//内訳が無ければ 5 分として数える (1 時間のキャッシュは使わない)
	out.cache_write_1h = std::min(written, hour);
	out.cache_write_5m = written - out.cache_write_1h;
	return out;
}

std::optional<FetchedPage> fetched_page(const Json& block) {
	const auto* content = object_at(block, "content");
	if (!content || string_at(*content, "type") != "web_fetch_result") return std::nullopt;	//失敗は web_fetch_tool_result_error
	const auto* document = object_at(*content, "content");
	const auto* source = document ? object_at(*document, "source") : nullptr;
	if (!source || string_at(*source, "type") != "text") return std::nullopt;	//PDF などは文を持たない
	return FetchedPage{string_at(*content, "url"), string_at(*document, "title"), string_at(*source, "data")};
}

bool has_type(const Json& block, std::initializer_list<std::string_view> types) {
	const auto type = string_at(block, "type");
	return std::find(types.begin(), types.end(), type) != types.end();
}

Json tools_of(const Request& request) {
	Json tools = Json::array();
	const auto domains = [&](Json tool) {
		if (!request.allowed_domains.empty()) tool["allowed_domains"] = request.allowed_domains;
		return tool;
	};
	const Json direct = Json::array({"direct"});
	if (request.web_search_uses > 0) tools.push_back(domains(Json{{"type", "web_search_20260318"}, {"name", "web_search"}, {"max_uses", request.web_search_uses}, {"allowed_callers", direct}}));
	if (request.web_fetch_uses > 0) {
		tools.push_back(domains(Json{{"type", "web_fetch_20260318"}, {"name", "web_fetch"}, {"max_uses", request.web_fetch_uses}, {"max_content_tokens", request.web_fetch_max_tokens},
			{"allowed_callers", direct}}));
	}
	for (const auto& tool : request.tools) tools.push_back(Json{{"name", tool.name}, {"description", tool.description}, {"input_schema", tool.input_schema}});
	return tools;
}

} // namespace

bool uses_fallback(const std::string& model) { return model.find("haiku") == std::string::npos; }

Json first_messages(const Request& request) {
	Json messages = Json::array();
	for (const auto& turn : request.history) {
		messages.push_back(Json{{"role", turn.assistant ? "assistant" : "user"}, {"content", Json::array({Json{{"type", "text"}, {"text", turn.text}}})}});
	}
	Json content = Json::array();
	for (const auto& image : request.images) {
		content.push_back(Json{{"type", "image"}, {"source", Json{{"type", "base64"}, {"media_type", image.media_type}, {"data", image.base64}}}});
	}
	content.push_back(Json{{"type", "text"}, {"text", request.prompt}});
	messages.push_back(Json{{"role", "user"}, {"content", std::move(content)}});
	return messages;
}

Json request_body(const Request& request, const std::string& model, const Json& messages) {
	Json output{{"effort", request.effort}};
	if (request.schema) output["format"] = Json{{"type", "json_schema"}, {"schema", *request.schema}};
	Json body{{"model", model}, {"max_tokens", request.max_tokens}};
	if (!request.system.empty()) body["system"] = request.system;
	body["output_config"] = std::move(output);
	if (uses_fallback(model)) body["fallbacks"] = "default";
	if (auto tools = tools_of(request); !tools.empty()) body["tools"] = std::move(tools);
	if (!request.tools.empty()) body["cache_control"] = Json{{"type", "ephemeral"}};
	body["messages"] = messages;
	return body;
}

CallEstimate estimate_of(const Request& request, const Json& body, bool first) {
	//画像の base64 は文として数えない。それ以外は送る JSON の全部を文として数える (送り直しでは道具の結果も入る)
	std::int64_t images = 0;
	Json counted = body;
	for (auto& message : counted.at("messages")) {
		if (!message.at("content").is_array()) continue;
		for (auto& block : message.at("content")) {
			if (string_at(block, "type") != "image") continue;
			++images;
			block["source"] = nullptr;
		}
	}
	CallEstimate out;
	out.input_tokens = text_tokens_upper_bound(lapilli::json::stringify(counted)) + images * kImageTokens;
	out.max_output_tokens = request.max_tokens;
	out.web_search_uses = request.web_search_uses;
	out.web_fetch_uses = request.web_fetch_uses;
	out.web_fetch_max_tokens = request.web_fetch_max_tokens;
	out.counts_turn = first;
	return out;
}

Response parse_response(const Json& body) {
	Response out;
	out.stop_reason = string_at(body, "stop_reason");
	out.model = string_at(body, "model");
	out.usage = usage_of(body);
	const auto found = body.is_object() ? body.find("content") : body.end();
	if (!body.is_object() || found == body.end() || !found->is_array()) return out;
	out.content = *found;
	for (const auto& block : out.content) {
		if (has_type(block, {"text"})) out.text = string_at(block, "text");
		if (has_type(block, {"web_fetch_tool_result"})) {
			if (auto page = fetched_page(block)) out.pages.push_back(std::move(*page));
		}
		//切り替えの前のモデルの分も請求される。1 つの単価では数えられないので、見積もり額で確定させる
		if (has_type(block, {"fallback"})) out.usage.reset();
	}
	return out;
}

std::vector<ToolCall> tool_calls_of(const Json& content) {
	std::vector<ToolCall> out;
	for (const auto& block : content) {
		if (!has_type(block, {"tool_use"})) continue;
		ToolCall call{string_at(block, "id"), string_at(block, "name"), block.value("input", Json())};
		if (call.id.empty()) return {};	//結果を結べない
		out.push_back(std::move(call));
	}
	return out;
}

Json echoable_content(const Json& content) {
	std::size_t boundary = content.size();
	for (std::size_t i = 0; i < content.size(); ++i) {
		if (has_type(content[i], {"fallback"})) boundary = i;
	}
	if (boundary == content.size()) return content;
	std::set<std::string> answered;
	for (std::size_t i = 0; i < boundary; ++i) {
		if (string_at(content[i], "type").ends_with("_tool_result")) answered.insert(string_at(content[i], "tool_use_id"));
	}
	std::set<std::string> kept_uses;
	Json out = Json::array();
	for (std::size_t i = 0; i < content.size(); ++i) {
		const auto& block = content[i];
		if (i < boundary) {
			const auto type = string_at(block, "type");
			if (type == "server_tool_use") {
				if (!answered.contains(string_at(block, "id"))) continue;
				kept_uses.insert(string_at(block, "id"));
			} else if (type.ends_with("_tool_result")) {
				if (!kept_uses.contains(string_at(block, "tool_use_id"))) continue;
			} else if (type != "text" && type != "fallback") {
				continue;
			}
		}
		out.push_back(block);
	}
	return out;
}

} // namespace concordia::ai
