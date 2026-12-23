#include "unity_hub/contract.hpp"

#include "http/zod_schema.hpp"

#include <algorithm>

namespace concordia::unity_hub {

namespace {

namespace zod = http::zod;
using lapilli::json::stringify;

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_lower(char c) { return c >= 'a' && c <= 'z'; }
bool is_alnum(char c) { return is_digit(c) || is_lower(c) || (c >= 'A' && c <= 'Z'); }

//[A-Za-z0-9._:-]{1,128}
bool is_request_id(std::string_view text) {
	return !text.empty() && text.size() <= 128 &&
		std::all_of(text.begin(), text.end(), [](char c) { return is_alnum(c) || c == '.' || c == '_' || c == ':' || c == '-'; });
}

//小文字で始まる語を . で 2〜4 個つないだ形
bool is_method_form(std::string_view text) {
	int words = 0;
	std::size_t start = 0;
	while (true) {
		const auto dot = text.find('.', start);
		const auto word = text.substr(start, dot == std::string_view::npos ? dot : dot - start);
		if (word.empty() || !is_lower(word[0]) || !std::all_of(word.begin(), word.end(), [](char c) { return is_lower(c) || is_digit(c); })) return false;
		++words;
		if (dot == std::string_view::npos) break;
		start = dot + 1;
	}
	return words >= 2 && words <= 4;
}

//YYYY-MM-DD か、その後ろに T と (改行の無い) 何か
bool is_due_date(std::string_view text) {
	if (text.size() < 10) return false;
	for (std::size_t i = 0; i < 10; ++i) {
		if (i == 4 || i == 7 ? text[i] != '-' : !is_digit(text[i])) return false;
	}
	return text.size() == 10 || (text[10] == 'T' && text.find_first_of("\r\n") == std::string_view::npos && text.find("\u2028") == std::string_view::npos &&
		text.find("\u2029") == std::string_view::npos);
}

zod::Type any_object() { return zod::object({}).passthrough(); }

const std::vector<std::pair<std::string, zod::Type>>& schemas() {
	static const auto table = [] {
		const auto id = zod::string().trim().min(1).max(128);
		const auto snowflake = zod::string().regex(is_discord_id);
		const auto project = zod::string().trim().min(1).max(64).regex(is_code);
		const auto channel = zod::object({{"channelId", snowflake}}).strict();
		const auto of_project = zod::object({{"project", project}}).strict();
		return std::vector<std::pair<std::string, zod::Type>>{
			{"hub.whoami", any_object()},
			{"hub.capabilities", any_object()},
			{"discord.channels.list", any_object()},
			{"discord.messages.list",
				zod::object({{"channelId", snowflake}, {"before", snowflake.optional()}, {"limit", zod::number().integer().min(1).max(50).optional()}}).strict()},
			{"discord.messages.post",
				zod::object({{"channelId", snowflake}, {"content", zod::string().min(1).max(2000)}, {"replyTo", snowflake.optional()}}).strict()},
			{"discord.reactions.add", zod::object({{"channelId", snowflake}, {"messageId", snowflake}, {"emoji", zod::string().trim().min(1).max(100)}}).strict()},
			{"discord.subscribe", channel},
			{"discord.unsubscribe", channel},
			{"breviarium.snapshot", zod::object({{"project", project.optional()}}).strict()},
			{"notion.board.query", zod::object({{"boardId", id}, {"cursor", zod::string().min(1).max(512).optional()}}).strict()},
			{"notion.board.update",
				zod::object({{"boardId", id}, {"pageId", id}, {"title", zod::string().min(1).max(2000).optional()}, {"status", zod::string().min(1).max(100).optional()},
								{"due", zod::string().regex(is_due_date).nullable().optional()}})
					.strict()},
			{"notion.board.create",
				zod::object({{"boardId", id}, {"title", zod::string().min(1).max(2000)}, {"status", zod::string().min(1).max(100).optional()}}).strict()},
			{"melpomene.report",
				zod::object({{"title", zod::string().trim().min(1).max(256)}, {"body", zod::string().max(60000)}, {"category", zod::string().trim().max(64).optional()},
								{"priority", zod::string().trim().max(32).optional()},
								{"labels", zod::array(zod::string().trim().min(1).max(50), std::nullopt, 10).optional()}, {"repo", zod::string().trim().min(3).max(140)}})
					.strict()},
			{"sprint.current", of_project},
			{"sprint.tasks.update",
				zod::object({{"taskId", id}, {"status", zod::enumeration({"open", "in_progress", "blocked", "done", "cancelled"})}}).strict()},
			{"calliope.product", of_project},
			{"calliope.refresh", of_project},
			{"spec.list", of_project},
			{"spec.get", zod::object({{"id", id}}).strict()},
			{"spec.review",
				zod::object({{"id", id}, {"decision", zod::enumeration({"accept", "reject"})}, {"comment", zod::string().max(2000).optional()}}).strict()},
		};
	}();
	return table;
}

const zod::Type* schema_of(std::string_view method) {
	for (const auto& [name, type] : schemas()) {
		if (name == method) return &type;
	}
	return nullptr;
}

Frame invalid(std::optional<std::string> id, std::string problem) {
	Frame out;
	out.id = std::move(id);
	out.problem = std::move(problem);
	return out;
}

} // namespace

std::string_view name_of(ErrorCode code) {
	switch (code) {
	case ErrorCode::unauthorized: return "unauthorized";
	case ErrorCode::forbidden: return "forbidden";
	case ErrorCode::not_found: return "not_found";
	case ErrorCode::invalid_request: return "invalid_request";
	case ErrorCode::rate_limited: return "rate_limited";
	case ErrorCode::upstream_unavailable: return "upstream_unavailable";
	case ErrorCode::internal: break;
	}
	return "internal";
}

int http_status_of(ErrorCode code) {
	switch (code) {
	case ErrorCode::unauthorized: return 401;
	case ErrorCode::forbidden: return 403;
	case ErrorCode::not_found: return 404;
	case ErrorCode::invalid_request: return 400;
	case ErrorCode::rate_limited: return 429;
	case ErrorCode::upstream_unavailable: return 502;
	case ErrorCode::internal: break;
	}
	return 500;
}

HubError current_error() {
	try {
		throw;
	} catch (const HubError& error) {
		return error;
	} catch (...) {
		return HubError(ErrorCode::internal, "internal error");
	}
}

Frame parse_frame(std::string_view text) {
	if (text.size() > kMaxFrameBytes) return invalid(std::nullopt, "frame too large");
	const auto value = lapilli::json::try_parse(text);
	if (!value) return invalid(std::nullopt, "frame is not JSON");
	if (!value->is_object()) return invalid(std::nullopt, "frame must be an object");
	const auto field = [&value](const char* name) {
		const auto it = value->find(name);
		return it == value->end() ? nullptr : &*it;
	};
	std::optional<std::string> id;
	if (const auto* raw = field("id"); raw && raw->is_string() && is_request_id(raw->get_ref<const std::string&>())) id = raw->get<std::string>();
	if (const auto* version = field("v"); !version || !version->is_number() || version->get<double>() != 1) return invalid(id, "unsupported protocol version");
	const auto* type = field("type");
	if (!type || !type->is_string()) return invalid(id, "type is required");
	Frame out;
	out.id = id;
	out.type = type->get<std::string>();
	if (const auto* payload = field("payload")) {
		if (!payload->is_object()) return invalid(id, "payload must be an object");
		out.payload = *payload;
	}
	if (out.type == "auth") {
		const auto token = out.payload.find("token");
		if (token == out.payload.end() || !token->is_string() || token->get_ref<const std::string&>().empty()) return invalid(id, "auth payload requires token");
		out.kind = Frame::Kind::auth;
		out.token = token->get<std::string>();
		return out;
	}
	if (!id) return invalid(std::nullopt, "id is required");
	if (!is_method_form(out.type)) return invalid(id, "unknown method format");
	out.kind = Frame::Kind::request;
	return out;
}

std::string result_frame(const std::string& id, const Json& payload) {
	return stringify(Json{{"v", 1}, {"id", id}, {"type", "result"}, {"payload", payload.is_null() ? Json::object() : payload}});
}

std::string error_frame(const std::optional<std::string>& id, ErrorCode code, const std::string& message) {
	Json out{{"v", 1}};
	if (id) out["id"] = *id;
	out["type"] = "error";
	out["payload"] = Json{{"code", name_of(code)}, {"message", message}};
	return stringify(out);
}

std::string event_frame(const std::string& event, const Json& data) {
	return stringify(Json{{"v", 1}, {"type", "event"}, {"payload", Json{{"event", event}, {"data", data.is_null() ? Json::object() : data}}}});
}

const std::vector<std::string>& method_names() {
	static const auto names = [] {
		std::vector<std::string> out;
		for (const auto& [name, type] : schemas()) out.push_back(name);
		return out;
	}();
	return names;
}

bool is_method(std::string_view name) { return schema_of(name) != nullptr; }

bool is_posting_method(std::string_view name) { return name == "discord.messages.post" || name == "melpomene.report"; }

Json check_payload(const std::string& method, const Json& payload) {
	const auto* type = schema_of(method);
	if (!type) throw HubError(ErrorCode::not_found, "unknown method: " + method);
	auto parsed = type->parse(payload);
	if (parsed.ok()) return std::move(*parsed.value);
	throw HubError(ErrorCode::invalid_request, first_issue(parsed.issues, "payload"));
}

std::string first_issue(const std::vector<Json>& issues, std::string_view root) {
	if (issues.empty()) return std::string(root) + ": invalid";
	std::string where;
	for (const auto& part : issues.front().at("path")) {
		if (!where.empty()) where += '.';
		where += part.is_string() ? part.get<std::string>() : stringify(part);
	}
	return (where.empty() ? std::string(root) : where) + ": " + issues.front().at("message").get<std::string>();
}

bool is_repo_name(std::string_view text) {
	const auto slash = text.find('/');
	if (slash == std::string_view::npos) return false;
	const auto owner = text.substr(0, slash);
	const auto name = text.substr(slash + 1);
	return !owner.empty() && !name.empty() && is_code(owner) && is_code(name);
}

bool is_code(std::string_view text) {
	return std::all_of(text.begin(), text.end(), [](char c) { return is_alnum(c) || c == '.' || c == '_' || c == '-'; });
}

bool is_discord_id(std::string_view text) { return text.size() >= 5 && text.size() <= 25 && std::all_of(text.begin(), text.end(), is_digit); }

} // namespace concordia::unity_hub
