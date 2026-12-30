// Domain: management
#include "management/mcp_server.hpp"

#include "interfaces/mcp_rpc.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace concordia::management {

namespace {

namespace zod = http::zod;
using interfaces::choice;
using interfaces::described;
using interfaces::Field;
using interfaces::optional;
using interfaces::text;
using interfaces::text_result;
using lapilli::json::Json;
using lapilli::json::stringify;

constexpr const char* kDefaultBaseUrl = "http://127.0.0.1:11111";
constexpr std::chrono::seconds kTimeout{15};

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
	interfaces::McpService service{"concordia-management", {}, [this](const interfaces::McpTool& chosen, const Json& input) {
		const auto tool = std::find_if(tools().begin(), tools().end(), [&](const Tool& candidate) { return candidate.name == chosen.name; });
		const auto wanted = tool->request(input);
		return request(wanted.method, wanted.path, wanted.body);
	}};
	for (const auto& tool : tools()) service.tools.push_back({tool.name, tool.description, tool.fields, std::nullopt});
	return interfaces::answer_line(service, line);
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
