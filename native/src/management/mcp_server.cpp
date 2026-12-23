#include "management/mcp_server.hpp"

#include "http/zod_schema.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <vector>

namespace concordia::management {

namespace {

namespace zod = http::zod;
using lapilli::json::Json;
using lapilli::json::stringify;

constexpr const char* kDefaultBaseUrl = "http://127.0.0.1:11111";
constexpr std::chrono::seconds kTimeout{15};
constexpr std::array<const char*, 5> kProtocolVersions = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05", "2024-10-07"};
constexpr int kMethodNotFound = -32601;
constexpr int kInternalError = -32603;

//---- 道具の入力。検査の型と、見せる JSON Schema を一緒に持つ

struct Field {
	std::string name;
	zod::Type type;
	Json schema;
	bool required = true;
};

Field optional(Field field) {
	field.type = field.type.optional();
	field.required = false;
	return field;
}

Field described(Field field, const char* description) {
	field.schema["description"] = description;
	return field;
}

Field text(const char* name, std::size_t min, std::size_t max) {
	Json schema{{"type", "string"}};
	auto type = zod::string();
	if (min > 0) {
		schema["minLength"] = min;
		type = type.min(min);
	}
	schema["maxLength"] = max;
	return {name, type.max(max), schema};
}

Field choice(const char* name, const std::vector<std::string>& values) { return {name, zod::enumeration(values), Json{{"type", "string"}, {"enum", values}}}; }

Json positive_schema() { return Json{{"type", "integer"}, {"exclusiveMinimum", 0}}; }

Field seqs() {
	return {"evidence_seqs", zod::array(zod::number().integer().positive(), 1, 200), Json{{"type", "array"}, {"items", positive_schema()}, {"minItems", 1}, {"maxItems", 200}}};
}

struct Tool {
	const char* name;
	const char* description;
	std::vector<Field> fields;
	//方法と path。body を送るなら入力から作る
	struct Request {
		std::string method;
		std::string path;
		std::optional<Json> body{};
	};
	std::function<Request(const Json& input)> request;
};

std::string request_path(const Json& input) { return "/v1/management/requests/" + lapilli::url::encode_uri_component(input.at("key").get<std::string>()); }

const std::vector<Tool>& tools() {
	static const std::vector<Tool> kTools = {
		{"read_management_context",
			"任務・未完了の依頼・直近の判断・処理済み位置・未処理の変更数・対象プロジェクトの稼働セッション・出所ごとの最終受信を返す。再開時は最初にこれを読む。", {},
			[](const Json&) { return Tool::Request{"GET", "/v1/management/context"}; }},
		{"read_management_changes",
			"処理済み位置 (または after) より後の変更を seq 昇順で返す。sources は出所ごとの最終受信時刻で、受信が無い出所は「変更なし」ではなく未接続の可能性がある。",
			{described(optional({"after", zod::number().integer().min(0), Json{{"type", "integer"}, {"minimum", 0}}}), "この seq より後を返す。省略時は処理済み位置"),
				optional({"limit", zod::number().integer().min(1).max(500), Json{{"type", "integer"}, {"minimum", 1}, {"maximum", 500}}})},
			[](const Json& input) {
				std::string query;
				for (const char* name : {"after", "limit"}) {
					if (input.contains(name)) query += (query.empty() ? "?" : "&") + std::string(name) + "=" + stringify(input.at(name));
				}
				return Tool::Request{"GET", "/v1/management/changes" + query};
			}},
		{"record_management_decision",
			"依頼しない判断 (wait/skip/investigate/attach) と理由を記録する。処理済み位置は判断か依頼の根拠に含めた変更までしか進められない。decision_key で冪等。",
			{text("decision_key", 1, 200), choice("verdict", {"wait", "skip", "investigate", "attach"}), seqs(), text("rationale", 1, 4000)},
			[](const Json& input) { return Tool::Request{"POST", "/v1/management/decisions", input}; }},
		{"submit_management_request",
			"Cc へ作業を依頼する。Cc が既存担当との照合・上限・人間判断の要否を判定し、受付状態を返す。結果が不明なら同じ request_key で照会または再送する。AI 由来だけの根拠は任務で許可された場合に限る。",
			{text("request_key", 1, 200), described(text("kind", 2, 41), "任務で許可された依頼種別"), text("project_code", 1, 64),
				described(text("target_key", 1, 200), "対象の決定的なキー (例: cf:variant/<id>)"), text("purpose", 1, 4000), text("completion_criteria", 1, 4000), seqs(),
				text("rationale", 1, 4000)},
			[](const Json& input) { return Tool::Request{"POST", "/v1/management/requests", input}; }},
		{"get_management_request", "request_key または依頼 ID から受付・実行・成果・受入の状態を返す。", {text("key", 1, 200)},
			[](const Json& input) { return Tool::Request{"GET", request_path(input)}; }},
		{"evaluate_management_request",
			"任務で自律評価を許可された依頼の成果を受け入れるか、効果を確認する。人間判断対象の依頼は評価できない。効果確認には任務から可視な根拠の seq が必要。結果が不明なら同じ key で状態を照会する。",
			{text("key", 1, 200), choice("action", {"accept", "effect_confirmed", "effect_not_met"}), optional(seqs()), optional(text("note", 0, 1000))},
			[](const Json& input) {
				auto body = input;
				body.erase("key");
				return Tool::Request{"POST", request_path(input) + "/evaluate", body};
			}},
		{"acknowledge_management_changes", "seq までの変更を処理済みにする。範囲内に判断も依頼も記録されていない変更があれば拒否される。",
			{{"seq", zod::number().integer().positive(), positive_schema()}},
			[](const Json& input) { return Tool::Request{"POST", "/v1/management/acknowledge", input}; }},
	};
	return kTools;
}

Json input_schema(const Tool& tool) {
	constexpr const char* kDialect = "http://json-schema.org/draft-07/schema#";
	if (tool.fields.empty()) return Json{{"$schema", kDialect}, {"type", "object"}, {"properties", Json::object()}};
	Json properties = Json::object();
	Json required = Json::array();
	for (const auto& field : tool.fields) {
		properties[field.name] = field.schema;
		if (field.required) required.push_back(field.name);
	}
	Json out{{"type", "object"}, {"properties", properties}};
	if (!required.empty()) out["required"] = required;
	out["additionalProperties"] = false;
	out["$schema"] = kDialect;
	return out;
}

Json list_tools() {
	Json out = Json::array();
	for (const auto& tool : tools()) {
		out.push_back(Json{{"name", tool.name}, {"description", tool.description}, {"inputSchema", input_schema(tool)}, {"execution", Json{{"taskSupport", "forbidden"}}}});
	}
	return Json{{"tools", out}};
}

Json initialized(const Json& params) {
	const auto wanted = params.is_object() ? params.value("protocolVersion", Json(nullptr)) : Json(nullptr);
	const auto known = std::find_if(kProtocolVersions.begin(), kProtocolVersions.end(), [&](const char* version) { return wanted == version; });
	return Json{{"protocolVersion", known == kProtocolVersions.end() ? kProtocolVersions.front() : *known}, {"capabilities", Json{{"tools", Json{{"listChanged", true}}}}},
		{"serverInfo", Json{{"name", "concordia-management"}, {"version", "0.1.0"}}}};
}

Json text_result(const std::string& body, bool error) {
	Json out{{"content", Json::array({Json{{"type", "text"}, {"text", body}}})}};
	if (error) out["isError"] = true;
	return out;
}

//SDK の getParseErrorMessage と同じ並べ方 (「文 at 場所」を行に分ける)
std::string issue_lines(const std::vector<Json>& issues) {
	std::string out;
	for (const auto& issue : issues) {
		std::string at;
		for (const auto& piece : issue.at("path")) {
			if (piece.is_number()) at += "[" + stringify(piece) + "]";
			else at += (at.empty() ? "" : ".") + piece.get<std::string>();
		}
		if (!out.empty()) out += "\n";
		out += issue.at("message").get<std::string>() + (at.empty() ? "" : " at " + at);
	}
	return out;
}

//入力の誤りなら nullopt にして文を error に置く
std::optional<Json> checked_input(const Tool& tool, const Json* arguments, std::string& error) {
	//入力の無い道具は object であることだけを見る
	if (tool.fields.empty()) {
		if (arguments != nullptr && arguments->is_object()) return Json::object();
		error = "Invalid input: expected object, received " + std::string(arguments == nullptr ? "undefined" : arguments->type_name());
		return std::nullopt;
	}
	zod::ObjectType::Shape shape;
	for (const auto& field : tool.fields) shape.emplace_back(field.name, field.type);
	auto outcome = zod::object(std::move(shape)).parse(arguments);
	if (!outcome.ok()) {
		error = issue_lines(outcome.issues);
		return std::nullopt;
	}
	return std::move(*outcome.value);
}

struct RpcError {
	int code;
	std::string message;
};

} // namespace

McpConfig read_mcp_config(const config::Env& env) {
	McpConfig out;
	out.base_url = config::trim(env.get("CONCORDIA_BASE_URL").value_or(kDefaultBaseUrl));
	while (out.base_url.ends_with('/')) out.base_url.pop_back();
	const auto token = env.get("CONCORDIA_MANAGEMENT_TOKEN");
	if (!token) throw std::runtime_error("CONCORDIA_MANAGEMENT_TOKEN is required");
	out.token = config::trim(*token);
	const auto id = env.get("CONCORDIA_MANAGEMENT_CF_CLIENT_ID");
	const auto secret = env.get("CONCORDIA_MANAGEMENT_CF_CLIENT_SECRET");
	if (id.has_value() != secret.has_value()) {
		throw std::runtime_error("CONCORDIA_MANAGEMENT_CF_CLIENT_ID and CONCORDIA_MANAGEMENT_CF_CLIENT_SECRET must be set together");
	}
	if (id) out.access.emplace(config::trim(*id), config::trim(*secret));
	return out;
}

std::optional<std::string> McpServer::handle(const std::string& line) const {
	const auto message = lapilli::json::try_parse(line);
	if (!message || !message->is_object() || !message->contains("method") || !message->at("method").is_string() || !message->contains("id")) return std::nullopt;
	const auto& id = message->at("id");
	if (!id.is_string() && !id.is_number_integer()) return std::nullopt;
	const auto method = message->at("method").get<std::string>();
	const auto params = message->value("params", Json(nullptr));
	try {
		Json result;
		if (method == "initialize") result = initialized(params);
		else if (method == "ping") result = Json::object();
		else if (method == "tools/list") result = list_tools();
		else if (method == "tools/call") result = call_tool(params);
		else throw RpcError{kMethodNotFound, "Method not found"};
		return stringify(Json{{"result", result}, {"jsonrpc", "2.0"}, {"id", id}});
	} catch (const RpcError& error) {
		return stringify(Json{{"jsonrpc", "2.0"}, {"id", id}, {"error", Json{{"code", error.code}, {"message", error.message}}}});
	}
}

Json McpServer::call_tool(const Json& params) const {
	if (!params.is_object() || !params.contains("name") || !params.at("name").is_string()) throw RpcError{kInternalError, "tools/call needs params.name"};
	const auto name = params.at("name").get<std::string>();
	const auto tool = std::find_if(tools().begin(), tools().end(), [&](const Tool& candidate) { return candidate.name == name; });
	if (tool == tools().end()) return text_result("MCP error -32602: Tool " + name + " not found", true);
	std::string error;
	const auto input = checked_input(*tool, params.contains("arguments") ? &params.at("arguments") : nullptr, error);
	if (!input) return text_result("MCP error -32602: Input validation error: Invalid arguments for tool " + name + ": " + error, true);
	const auto wanted = tool->request(*input);
	return request(wanted.method, wanted.path, wanted.body);
}

Json McpServer::request(const std::string& method, const std::string& path, const std::optional<Json>& body) const {
	lapilli::http::ClientRequest out;
	out.method = method;
	out.url = config_.base_url + path;
	out.headers = {{"content-type", "application/json"}, {"authorization", "Bearer " + config_.token}};
	if (config_.access) {
		out.headers.emplace_back("cf-access-client-id", config_.access->first);
		out.headers.emplace_back("cf-access-client-secret", config_.access->second);
	}
	if (body) out.body = stringify(*body);
	out.connect_timeout = kTimeout;
	out.timeout = kTimeout;
	int status = 0;
	bool ok = false;
	Json answer;
	try {
		const auto response = fetch_(out);
		status = response.status;
		ok = response.ok();
		answer = lapilli::json::try_parse(response.body).value_or(Json(response.body));
	} catch (const std::exception& failure) {
		//送った後に答えを失った場合を含む。依頼は同じ request_key で送り直すか照会する
		answer = Json{{"error", "result_unknown"}, {"detail", failure.what()}};
	}
	return ok ? text_result(stringify(answer, 2), false)
	          : text_result("concordia management call failed (" + std::to_string(status) + "): " + stringify(answer), true);
}

} // namespace concordia::management
