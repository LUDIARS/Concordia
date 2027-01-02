// 外部エージェント宛て指令の口。説明は instructions_routes.hpp。
// 要求の検査は TS 版 src/agent-instructions/instruction-requests.ts と同じ文言・同じ順番。
#include "http/instructions_routes.hpp"

#include "http/local_operator.hpp"
#include "desk/policy.hpp"
#include "http/zod_check.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <set>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
namespace ai = agent_instructions;

namespace {

constexpr std::string_view kPath = "/v1/instructions";
constexpr std::size_t kMaxBodyBytes = 64 * 1024;

ServerResponse json_response(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

struct RequestError {
	std::string code;
	std::string message;
};

ServerResponse fail(int status, const RequestError& error) {
	return json_response(status, Json{{"error", {{"code", error.code}, {"message", error.message}}}});
}

const RequestError kNotJson{"invalid_body", "本文は Content-Type: application/json の JSON オブジェクトで送ってください"};
const RequestError kNotFound{"not_found", "その指令はありません。 id と agent を確かめてください"};
const RequestError kLocalOnly{"local_only", "この操作は許可されていません"};

//Content-Type が application/json で、本文が JSON として読めるときだけ返す
std::optional<Json> read_json(const ServerRequest& request) {
	const auto content_type = request.header("content-type").value_or("");
	std::string lower = content_type;
	std::transform(lower.begin(), lower.end(), lower.begin(), [](char c) {
		return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
	});
	if (lower.find("application/json") == std::string::npos) return std::nullopt;
	lapilli::json::JsonLimits limits;
	limits.max_bytes = kMaxBodyBytes;
	return lapilli::json::try_parse(request.body, limits);
}

// ---- 要求の形の検査 (TS 版 instruction-requests.ts) ----

template <class T>
struct Parsed {
	std::optional<T> value;
	std::optional<RequestError> error;
};

std::string join_agents() { return "dots / duet / muse / grok / gemini"; }
std::string join_types() { return "notify_only / run_task / status_query / playtest / card_triage"; }
std::string join_statuses() { return "pending / acked / done / failed"; }

//未知の項目 (strict)。あれば最初の 1 件分だけ返す (TS 版 describe と同じ)
std::optional<RequestError> unknown_field(const Json& body, const std::set<std::string>& known) {
	std::string keys;
	for (auto it = body.begin(); it != body.end(); ++it) {
		if (known.count(it.key()) == 0) keys += (keys.empty() ? "" : ", ") + it.key();
	}
	if (keys.empty()) return std::nullopt;
	return RequestError{"unknown_field", "決められていない項目 " + keys + " を外してください"};
}

//trim して 1〜max コードポイントの文字列。問題があれば error
Parsed<std::string> text_field(const Json& body, const std::string& name, const std::string& label, std::size_t max) {
	const auto it = body.find(name);
	if (it == body.end()) return {std::nullopt, RequestError{"missing_field", name + " は必須です"}};
	if (!it->is_string()) {
		return {std::nullopt, RequestError{"invalid_field", name + ": " + label + " は文字列で送ってください"}};
	}
	const auto value = desk::js_trim_all(it->get<std::string>());
	if (value.empty()) {
		return {std::nullopt, RequestError{"invalid_field", name + ": " + label + " を 1 文字以上入れてください"}};
	}
	if (desk::code_point_count(value) > max) {
		return {std::nullopt,
			RequestError{"invalid_field", name + ": " + label + " は " + std::to_string(max) + " 文字以内にしてください"}};
	}
	return {value, std::nullopt};
}

Parsed<std::string> agent_field(const Json& body) {
	const auto it = body.find("agent");
	if (it == body.end()) return {std::nullopt, RequestError{"missing_field", "agent は必須です"}};
	if (!it->is_string() || !ai::is_instruction_agent(it->get<std::string>())) {
		return {std::nullopt, RequestError{"invalid_field", "agent: agent は " + join_agents() + " のどれかにしてください"}};
	}
	return {it->get<std::string>(), std::nullopt};
}

//JSON オブジェクトで、文字列化して max バイト以内。省略可なら present=false
struct ObjectField {
	bool present = false;
	Json value = Json::object();
	std::optional<RequestError> error;
};

ObjectField object_field(const Json& body, const std::string& name, std::size_t max_bytes) {
	const auto it = body.find(name);
	if (it == body.end()) return {};
	if (!it->is_object()) {
		return {false, Json::object(), RequestError{"invalid_field", name + ": " + name + " は JSON のオブジェクトで送ってください"}};
	}
	if (lapilli::json::stringify(*it).size() > max_bytes) {
		return {false, Json::object(),
			RequestError{"invalid_field", name + ": " + name + " は JSON にして " + std::to_string(max_bytes) + " バイト以内にしてください"}};
	}
	return {true, *it, std::nullopt};
}

Parsed<ai::RegisterInput> parse_register(const Json& body) {
	if (!body.is_object()) return {std::nullopt, RequestError{"invalid_body", "本文は JSON のオブジェクトで送ってください"}};
	//zod は項目の順 (agent, type, title, body, params) に検査し、未知の項目は最後に付く。
	//describe は最初の issue を返すので、項目の誤りを未知の項目より先に見る
	const auto agent = agent_field(body);
	if (agent.error) return {std::nullopt, agent.error};
	const auto type_it = body.find("type");
	if (type_it == body.end()) return {std::nullopt, RequestError{"missing_field", "type は必須です"}};
	if (!type_it->is_string() || !ai::is_instruction_type(type_it->get<std::string>())) {
		return {std::nullopt,
			RequestError{"unsupported_type", "type: type は " + join_types() + " のどれかにしてください (それ以外の type は使えません)"}};
	}
	const auto title = text_field(body, "title", "title", ai::kTitleMaxChars);
	if (title.error) return {std::nullopt, title.error};
	const auto text = text_field(body, "body", "body", ai::kBodyMaxChars);
	if (text.error) return {std::nullopt, text.error};
	const auto params = object_field(body, "params", ai::kParamsMaxBytes);
	if (params.error) return {std::nullopt, params.error};
	if (const auto unknown = unknown_field(body, {"agent", "type", "title", "body", "params"})) {
		return {std::nullopt, unknown};
	}
	ai::RegisterInput input;
	input.agent = *agent.value;
	input.type = type_it->get<std::string>();
	input.title = *title.value;
	input.body = *text.value;
	input.params = params.value;
	return {input, std::nullopt};
}

struct ResultRequest {
	std::string agent;
	std::string status;
	std::string summary;
	std::optional<Json> detail;
};

Parsed<ResultRequest> parse_result(const Json& body) {
	if (!body.is_object()) return {std::nullopt, RequestError{"invalid_body", "本文は JSON のオブジェクトで送ってください"}};
	const auto agent = agent_field(body);
	if (agent.error) return {std::nullopt, agent.error};
	const auto status_it = body.find("status");
	if (status_it == body.end()) return {std::nullopt, RequestError{"missing_field", "status は必須です"}};
	if (!status_it->is_string() || (status_it->get<std::string>() != "done" && status_it->get<std::string>() != "failed")) {
		return {std::nullopt, RequestError{"invalid_field", "status: status は done か failed にしてください"}};
	}
	const auto summary = text_field(body, "summary", "summary", ai::kRequestSummaryMaxChars);
	if (summary.error) return {std::nullopt, summary.error};
	const auto detail = object_field(body, "detail", ai::kDetailMaxBytes);
	if (detail.error) return {std::nullopt, detail.error};
	if (const auto unknown = unknown_field(body, {"agent", "status", "summary", "detail"})) {
		return {std::nullopt, unknown};
	}
	ResultRequest out;
	out.agent = *agent.value;
	out.status = status_it->get<std::string>();
	out.summary = *summary.value;
	if (detail.present) out.detail = detail.value;
	return {out, std::nullopt};
}

Parsed<std::string> parse_ack(const Json& body) {
	if (!body.is_object()) return {std::nullopt, RequestError{"invalid_body", "本文は JSON のオブジェクトで送ってください"}};
	const auto agent = agent_field(body);
	if (agent.error) return {std::nullopt, agent.error};
	if (const auto unknown = unknown_field(body, {"agent"})) return {std::nullopt, unknown};
	return agent;
}

std::optional<std::string> query_value(const std::string& query, std::string_view name) {
	std::size_t at = 0;
	while (at <= query.size()) {
		const std::size_t end = std::min(query.find('&', at), query.size());
		const std::string_view part(query.data() + at, end - at);
		const std::size_t eq = part.find('=');
		if (part.substr(0, eq) == name) {
			const auto raw = eq == std::string_view::npos ? std::string_view() : part.substr(eq + 1);
			const auto decoded = lapilli::url::decode_uri_component(raw);
			return decoded ? *decoded : std::string(raw);
		}
		at = end + 1;
	}
	return std::nullopt;
}

struct PollQuery {
	std::string agent;
	std::string status = "pending";
	std::int64_t limit = ai::kPollDefaultLimit;
};

Parsed<PollQuery> parse_poll_query(const std::string& query) {
	const auto agent = query_value(query, "agent");
	if (!agent || agent->empty()) {
		return {std::nullopt, RequestError{"missing_field", "agent を query に付けてください (例: ?agent=muse)"}};
	}
	if (!ai::is_instruction_agent(*agent)) {
		return {std::nullopt, RequestError{"invalid_field", "agent は " + join_agents() + " のどれかにしてください"}};
	}
	PollQuery out;
	out.agent = *agent;
	if (const auto status = query_value(query, "status")) {
		if (!ai::is_instruction_status(*status)) {
			return {std::nullopt,
				RequestError{"invalid_field", "status は " + join_statuses() + " のどれかにしてください (省略時は pending)"}};
		}
		out.status = *status;
	}
	if (const auto raw = query_value(query, "limit")) {
		const bool digits = !raw->empty() && raw->size() <= 3 &&
			std::all_of(raw->begin(), raw->end(), [](char c) { return c >= '0' && c <= '9'; });
		const std::int64_t limit = digits ? std::stoll(*raw) : 0;
		if (!digits || limit < ai::kPollMinLimit || limit > ai::kPollMaxLimit) {
			return {std::nullopt, RequestError{"invalid_field",
									  "limit は " + std::to_string(ai::kPollMinLimit) + "〜" + std::to_string(ai::kPollMaxLimit) +
										  " の整数にしてください (省略時は " + std::to_string(ai::kPollDefaultLimit) + ")"}};
		}
		out.limit = limit;
	}
	return {out, std::nullopt};
}

Json parse_stored(const std::string& raw, const Json& fallback) {
	const auto parsed = lapilli::json::try_parse(raw);
	return parsed ? *parsed : fallback;
}

Json nullable(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

//ポーリングで渡す 1 件 (TS 版 DeliveredInstruction)
Json delivered_json(const ai::Instruction& row) {
	Json out = Json::object();
	out["id"] = row.id;
	out["type"] = row.type;
	out["title"] = row.title;
	out["body"] = row.body;
	out["params"] = parse_stored(row.params, Json::object());
	out["createdAt"] = row.created_at;
	return out;
}

//状態確認の 1 件 (TS 版 InstructionState)
Json state_json(const ai::Instruction& row) {
	Json out = Json::object();
	out["id"] = row.id;
	out["agent"] = row.agent;
	out["type"] = row.type;
	out["title"] = row.title;
	out["status"] = row.status;
	out["createdAt"] = row.created_at;
	out["ackedAt"] = nullable(row.acked_at);
	out["finishedAt"] = nullable(row.finished_at);
	out["resultSummary"] = nullable(row.result_summary);
	return out;
}

ServerResponse too_large() {
	return fail(413, {"too_large", "本文は " + std::to_string(kMaxBodyBytes) + " バイト以内にしてください"});
}

} // namespace

bool instructions_routes_need_lane(const ServerRequest& request) {
	return request.path == kPath || request.path.rfind(std::string(kPath) + "/", 0) == 0;
}

std::optional<ServerResponse> handle_instructions(const MuseInstructionRouteDeps& deps, const ServerRequest& request,
	const RequestContext& context) {
	if (!instructions_routes_need_lane(request)) return std::nullopt;
	if (!deps.repo) return std::nullopt;	//CONCORDIA_INSTRUCTIONS が切なら生やさない (404)
	auto& repo = *deps.repo;
	try {
		if (!local_operator(request, context)) {
			const auto g = verified_relay(deps.verify_relay, request, context);
			if (!g || !ai::is_instruction_id(g->resource)) return fail(403, kLocalOnly);
			const auto row = repo.find(g->resource);
			if (!row || row->agent != "muse" || row->type != "run_task") return fail(403, kLocalOnly);
			const auto params = parse_stored(row->params, Json::object());
			if (!params.contains("project") || params.at("project") != g->project) return fail(403, kLocalOnly);
			//主体の束縛: 指令が subject / assignee を持つなら、検証済み主体と一致しない中継は通さない
			for (const char* key : {"subject", "assignee"}) {
				if (params.contains(key) && params.at(key) != g->subject) return fail(403, kLocalOnly);
			}
			if (g->op == RelayOp::poll && request.method == "GET" && request.path == kPath) {
				const auto q = parse_poll_query(request.query);
				if (q.error || q.value->agent != row->agent || q.value->status != "pending") return fail(403, kLocalOnly);
				// Never run the global poll/requeue for a scoped reader.
				Json rows = Json::array();
				if (row->status == "pending") rows.push_back(delivered_json(*row));
				return json_response(200, Json{{"data", {{"instructions", rows}}}});
			}
			const auto prefix = std::string(kPath) + "/" + g->resource;
			const bool ack = g->op == RelayOp::ack && request.path == prefix + "/ack";
			const bool result = g->op == RelayOp::result && request.path == prefix + "/result" && row->acked_at;
			if (request.method != "POST" || (!ack && !result)) return fail(403, kLocalOnly);
		}
		if (request.path == kPath) {
			if (request.method == "POST") {
				if (request.body.size() > kMaxBodyBytes) return too_large();
				const auto body = read_json(request);
				if (!body) return fail(400, kNotJson);
				const auto parsed = parse_register(*body);
				if (parsed.error) return fail(400, *parsed.error);
				//冪等キー (CC-INST-INV-14、TS 版と同じ): 同じキー・同じ内容の再送は最初の指令を返し、
				//内容が違う再送は 409。キーは params.dedupe_key へ idem:<sha256> として確定する
				const auto idempotency_key = request.header("idempotency-key").value_or("");
				if (!idempotency_key.empty()) {
					const bool bad_key = idempotency_key.size() > 200 ||
						std::any_of(idempotency_key.begin(), idempotency_key.end(),
							[](unsigned char c) { return c < 0x20 || c == 0x7f; });
					if (bad_key) return fail(400, {"invalid_idempotency_key", "Idempotency-Key は制御文字なし 200 文字以内にしてください"});
					const std::string dedupe_key = "idem:" + lapilli::crypto::sha256_hex(idempotency_key);
					auto input = *parsed.value;
					const auto given = input.params.find("dedupe_key");
					if (given != input.params.end() && given->is_string() && !given->get<std::string>().empty() &&
						given->get<std::string>() != dedupe_key) {
						return fail(409, {"idempotency_conflict", "同じ Idempotency-Key で内容の違う指令が既に登録されています。キーを変えるか、既存の指令を確かめてください"});
					}
					input.params["dedupe_key"] = dedupe_key;
					const auto once = repo.register_once(input);
					const auto row = repo.find(once.id);
					if (!row) return fail(500, {"internal_error", "処理できませんでした。同じ Idempotency-Key で送り直してください"});
					if (once.duplicate) {
						auto stored_params = parse_stored(row->params, Json::object());
						stored_params.erase("dedupe_key");
						auto sent_params = input.params;
						sent_params.erase("dedupe_key");
						if (row->agent != input.agent || row->type != input.type || row->title != input.title ||
							row->body != input.body || ai::canonical_json(stored_params) != ai::canonical_json(sent_params)) {
							return fail(409, {"idempotency_conflict", "同じ Idempotency-Key で内容の違う指令が既に登録されています。キーを変えるか、既存の指令を確かめてください"});
						}
					}
					Json out = Json::object();
					out["id"] = row->id;
					out["status"] = row->status;
					out["createdAt"] = row->created_at;
					out["dedupeKey"] = dedupe_key;
					return json_response(once.duplicate ? 200 : 201,
						Json{{"duplicate", once.duplicate}, {"data", {{"instruction", out}}}});
				}
				const auto instruction = repo.register_instruction(*parsed.value);
				if (deps.log) {
					deps.log("agent instruction registered id=" + instruction.id + " agent=" + parsed.value->agent +
						" type=" + parsed.value->type);
				}
				Json out = Json::object();
				out["id"] = instruction.id;
				out["status"] = instruction.status;
				out["createdAt"] = instruction.created_at;
				out["dedupeKey"] = instruction.dedupe_key;
				return json_response(201, Json{{"data", {{"instruction", out}}}});
			}
			if (request.method == "GET" || request.method == "HEAD") {
				const auto parsed = parse_poll_query(request.query);
				if (parsed.error) return fail(400, *parsed.error);
				Json instructions = Json::array();
				for (const auto& row : repo.poll(parsed.value->agent, parsed.value->status, parsed.value->limit)) {
					instructions.push_back(delivered_json(row));
				}
				return json_response(200, Json{{"data", {{"instructions", instructions}}}});
			}
			return fail(404, {"not_found", "このパスはありません。 /v1/instructions の決められた口だけが使えます"});
		}
		// /v1/instructions/:id[/ack|/result]
		const auto rest = std::string_view(request.path).substr(kPath.size() + 1);
		std::string_view tail;
		std::string_view raw_id = rest;
		if (const auto slash = rest.find('/'); slash != std::string_view::npos) {
			raw_id = rest.substr(0, slash);
			tail = rest.substr(slash + 1);
		}
		const auto decoded = lapilli::url::decode_uri_component(raw_id);
		const std::string id = decoded ? *decoded : std::string(raw_id);
		const bool valid_id = ai::is_instruction_id(id);
		if (tail.empty() && (request.method == "GET" || request.method == "HEAD")) {
			const auto row = valid_id ? repo.find(id) : std::nullopt;
			if (!row) return fail(404, kNotFound);
			return json_response(200, Json{{"data", {{"instruction", state_json(*row)}}}});
		}
		if (request.method == "POST" && (tail == "ack" || tail == "result")) {
			if (!valid_id) return fail(404, kNotFound);
			if (request.body.size() > kMaxBodyBytes) return too_large();
			const auto body = read_json(request);
			if (!body) return fail(400, kNotJson);
			if (tail == "ack") {
				const auto parsed = parse_ack(*body);
				if (parsed.error) return fail(400, *parsed.error);
				const auto outcome = repo.ack(id, *parsed.value);
				if (outcome.kind == ai::AckOutcome::Kind::not_found) return fail(404, kNotFound);
				if (outcome.kind == ai::AckOutcome::Kind::conflict) {
					return fail(409, {"already_finished",
										 "この指令は " + outcome.status + " で終わっています。 ack は送り直さず次の指令へ進んでください"});
				}
				const bool duplicate = outcome.kind == ai::AckOutcome::Kind::duplicate;
				Json out = Json::object();
				out["id"] = id;
				out["status"] = outcome.status;
				out["ackedAt"] = outcome.acked_at;
				return json_response(duplicate ? 200 : 202, Json{{"duplicate", duplicate}, {"data", {{"instruction", out}}}});
			}
			const auto parsed = parse_result(*body);
			if (parsed.error) return fail(400, *parsed.error);
			const auto outcome = repo.record_result(id, parsed.value->agent, parsed.value->status, parsed.value->summary,
				parsed.value->detail);
			if (outcome.kind == ai::ResultOutcome::Kind::not_found) return fail(404, kNotFound);
			if (outcome.kind == ai::ResultOutcome::Kind::conflict) {
				return fail(409, {"result_conflict",
									 "この指令には別の結果 (" + outcome.status + ") が記録済みです。 同じ結果の再送だけが受け付けられます"});
			}
			const bool duplicate = outcome.kind == ai::ResultOutcome::Kind::duplicate;
			Json out = Json::object();
			out["id"] = id;
			out["status"] = outcome.status;
			out["finishedAt"] = outcome.finished_at;
			return json_response(duplicate ? 200 : 202,
				Json{{"delivered", true}, {"failed", false}, {"duplicate", duplicate}, {"data", {{"instruction", out}}}});
		}
		return fail(404, {"not_found", "このパスはありません。 /v1/instructions の決められた口だけが使えます"});
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("agent-instructions request failed: ") + error.what());
		return fail(500, {"internal_error",
							 "処理できませんでした。 ack / result は同じ内容で再送できます (冪等)。 登録は GET で積まれていないか確かめてから送り直してください"});
	}
}

} // namespace concordia::http
