// Domain: http-interface
#include "http/instruction_routes.hpp"

#include "federation/transport_policy.hpp"
#include "http/admin_guard.hpp"
#include "http/zod_schema.hpp"
#include "shared/number_text.hpp"
#include "web_sso/policy.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

namespace concordia::http {

using cron::Outcome;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kRoot = "/v1/instructions";
constexpr std::size_t kBodyLimit = 64 * 1024;
const std::string kNotFound = "その指令はありません。 id と agent を確かめてください";

//断る答え。{"error": {code, message}}
struct Refusal {
	int status = 400;
	std::string code;
	std::string message;
};
ServerResponse refuse(const Refusal& refusal) { return json_response(refusal.status, Json{{"error", Json{{"code", refusal.code}, {"message", refusal.message}}}}); }

const std::string& agent_names() {
	static const std::string kNames = lapilli::text::js_join(cron::agents(), " / ");
	return kNames;
}

//inst:<agent>:<YYYYMMDDTHHMMSSZ>:<6 桁 hex>
bool is_instruction_id(const std::string& id) {
	const auto parts = lapilli::text::split(id, ':');
	if (parts.size() != 4 || parts[0] != "inst" || parts[1].empty() || parts[1].size() > 32 || parts[1][0] < 'a' || parts[1][0] > 'z') return false;
	const auto digits = [](std::string_view text) { return text.find_first_not_of("0123456789") == std::string_view::npos; };
	const auto& stamp = parts[2];
	return parts[1].find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos && stamp.size() == 16 && digits(stamp.substr(0, 8)) && stamp[8] == 'T' && digits(stamp.substr(9, 6)) &&
		stamp[15] == 'Z' && parts[3].size() == 6 && parts[3].find_first_not_of("0123456789abcdef") == std::string::npos;
}

const zod::Type& agent_type() {
	static const zod::Type kType = zod::enumeration(cron::agents());
	return kType;
}
const zod::Type& ack_schema() {
	static const zod::Type kSchema = zod::object({{"agent", agent_type()}}).strict();
	return kSchema;
}
const zod::Type& result_schema() {
	static const zod::Type kSchema = zod::object({{"agent", agent_type()}, {"status", zod::enumeration({"done", "failed"})},
		{"summary", zod::string().trim().min(1, "summary を 1 文字以上入れてください").max(400, "summary は 400 文字以内にしてください")},
		{"detail", zod::record(zod::unknown()).refine([](const Json& value) { return lapilli::json::stringify(value).size() <= 16000; }, "detail は JSON にして 16000 バイト以内にしてください").optional()}}).strict();
	return kSchema;
}

//zod の最初の指摘を、直し方の分かる文にする
Refusal describe(const std::vector<Json>& issues) {
	const auto& issue = issues.front();
	const auto code = issue.at("code").get<std::string>();
	if (code == "unrecognized_keys") return {400, "unknown_field", "決められていない項目 " + lapilli::text::js_join(issue.at("keys").get<std::vector<std::string>>(), ", ") + " を外してください"};
	const auto& path = issue.at("path");
	const bool type = code == "invalid_type";
	if (path.empty()) return type ? Refusal{400, "invalid_body", "本文は JSON のオブジェクトで送ってください"} : Refusal{400, "invalid_field", issue.at("message").get<std::string>()};
	const auto field = path.at(0).get<std::string>();
	if (type && issue.value("received", "") == "undefined") return {400, "missing_field", field + " は必須です"};
	auto message = issue.at("message").get<std::string>();
	if (field == "agent") message = "agent は " + agent_names() + " のどれかにしてください";
	else if (field == "status") message = "status は done か failed にしてください";
	else if (field == "summary" && type) message = "summary は文字列で送ってください";
	return {400, "invalid_field", field + ": " + message};
}

struct Body {
	std::optional<Json> value;
	ServerResponse refused;
};
Body read_body(const ServerRequest& request, const zod::Type& schema) {
	const auto type = lapilli::text::ascii_lower(request.header("content-type").value_or(""));
	const auto raw = type.find("application/json") == std::string::npos ? std::nullopt : lapilli::json::try_parse(request.body);
	if (!raw) return {std::nullopt, refuse({400, "invalid_body", "本文は Content-Type: application/json の JSON オブジェクトで送ってください"})};
	auto parsed = schema.parse(*raw);
	if (!parsed.ok()) return {std::nullopt, refuse(describe(parsed.issues))};
	return {std::move(parsed.value), {}};
}

struct Query {
	std::optional<std::string> agent;
	std::optional<std::string> status;
	std::int64_t limit = 0;
	std::optional<Refusal> refusal;
};
//history は省略と空を「全部」とみなす。poll は agent が必須で、status は pending が既定
Query read_query(const ServerRequest& request, bool history) {
	const auto values = lapilli::url::parse_query(request.query);
	const auto get = [&](std::string_view name) { return lapilli::url::query_get(values, name); };
	const std::string tail = history ? " (省略時は全部)" : "";
	const auto bad = [](std::string message) {
		Query out;
		out.refusal = Refusal{400, "invalid_field", std::move(message)};
		return out;
	};
	Query out;
	out.agent = get("agent");
	if (out.agent && out.agent->empty()) out.agent.reset();
	if (!out.agent && !history) {
		out.refusal = Refusal{400, "missing_field", "agent を query に付けてください (例: ?agent=muse)"};
		return out;
	}
	if (out.agent && !cron::is_agent(*out.agent)) return bad("agent は " + agent_names() + " のどれかにしてください" + tail);
	out.status = get("status");
	if (history && out.status && out.status->empty()) out.status.reset();
	if (!history && !out.status) out.status = "pending";
	if (out.status && *out.status != "pending" && *out.status != "acked" && *out.status != "done" && *out.status != "failed") {
		return bad("status は pending / acked / done / failed のどれかにしてください (省略時は" + std::string(history ? "全部" : " pending") + ")");
	}
	const auto limit = get("limit");
	const std::int64_t most = history ? 100 : 20;
	const std::int64_t usual = history ? 50 : 10;
	out.limit = usual;
	if (limit && !(history && limit->empty())) {
		const bool digits = !limit->empty() && limit->size() <= 3 && limit->find_first_not_of("0123456789") == std::string::npos;
		out.limit = digits ? shared::require_integer<long long>(*limit) : 0;
	}
	if (out.limit < 1 || out.limit > most) return bad("limit は 1〜" + std::to_string(most) + " の整数にしてください (省略時は " + std::to_string(usual) + ")");
	return out;
}

ServerResponse ack(const InstructionRouteDeps& deps, const ServerRequest& request, const std::string& id) {
	const auto body = read_body(request, ack_schema());
	if (!body.value) return body.refused;
	const auto answer = deps.instructions->ack(id, body.value->at("agent").get<std::string>());
	if (answer.outcome == Outcome::not_found) return refuse({404, "not_found", kNotFound});
	if (answer.outcome == Outcome::conflict) return refuse({409, "already_finished", "この指令は " + answer.status + " で終わっています。 ack は送り直さず次の指令へ進んでください"});
	const bool duplicate = answer.outcome == Outcome::duplicate;
	return json_response(duplicate ? 200 : 202, Json{{"duplicate", duplicate}, {"data", Json{{"instruction", Json{{"id", id}, {"status", answer.status}, {"ackedAt", answer.at}}}}}});
}

ServerResponse result(const InstructionRouteDeps& deps, const ServerRequest& request, const std::string& id) {
	const auto body = read_body(request, result_schema());
	if (!body.value) return body.refused;
	const auto text = [&](const char* key) { return body.value->at(key).get<std::string>(); };
	const auto answer = deps.instructions->result(id, text("agent"), text("status"), text("summary"), body.value->contains("detail") ? std::optional(body.value->at("detail")) : std::nullopt);
	if (answer.outcome == Outcome::not_found) return refuse({404, "not_found", kNotFound});
	if (answer.outcome == Outcome::conflict) return refuse({409, "result_conflict", "この指令には別の結果 (" + answer.status + ") が記録済みです。 同じ結果の再送だけが受け付けられます"});
	const bool duplicate = answer.outcome == Outcome::duplicate;
	return json_response(duplicate ? 200 : 202, Json{{"delivered", true}, {"failed", false}, {"duplicate", duplicate}, {"data", Json{{"instruction", Json{{"id", id}, {"status", answer.status}, {"finishedAt", answer.at}}}}}});
}

// A loopback peer may be a TLS terminator. Forwarding metadata never grants local access.
bool forwarded_request(const ServerRequest& request) {
	for (const auto& field : request.headers) {
		const auto name = lapilli::text::ascii_lower(field.first);
		if (name == "forwarded" || name == "via" || name == "x-real-ip" || name.starts_with("x-forwarded-") ||
			name.starts_with("cf-") || name.starts_with("cloudfront-") || name == "origin") return true;
		if (name == "sec-fetch-site" && (field.second != "same-origin" || request.method != "GET")) return true;
	}
	return false;
}

//鍵の判定。通れば束縛先 agent (共用鍵は空文字)、通らなければ nullopt (CC-INST-INV-13)
std::optional<std::string> key_bound_agent(const InstructionRouteDeps& deps, const ServerRequest& request) {
	int count = 0;
	for (const auto& field : request.headers) {
		const auto name = lapilli::text::ascii_lower(field.first);
		if (name == "x-excubitor-token" || name == "authorization") ++count;
	}
	if (count != 1) return std::nullopt;
	auto presented = lapilli::text::js_trim(request.header("x-excubitor-token").value_or(""));
	if (presented.empty()) presented = lapilli::text::js_trim(request.header("authorization").value_or(""));
	if (presented.empty()) return std::nullopt;
	const auto presented_hash = lapilli::crypto::sha256_raw(presented);
	const auto matches = [&](const std::optional<std::string>& expected) {
		return expected && !expected->empty() &&
			lapilli::crypto::constant_time_equal(presented_hash, lapilli::crypto::sha256_raw(*expected));
	};
	try {
		if (deps.token_for_agent) {
			for (const auto& agent : cron::agents()) {
				if (matches(deps.token_for_agent(agent))) return agent;
			}
		}
		const bool require_bound = deps.require_bound && deps.require_bound();
		if (!require_bound && matches(deps.token ? deps.token() : std::nullopt)) return std::string();
	} catch (const std::exception&) {
		return std::nullopt;	//読めない鍵では通さない
	}
	return std::nullopt;
}

ServerResponse answer(const InstructionRouteDeps& deps, const ServerRequest& request, const std::string& rest) {
	const auto parts = path_segments(rest);
	const web_sso::HeaderReader header = [&request](std::string_view name) { return request.header(name); };
	const bool local = federation::is_loopback_address(request.remote_address) && !forwarded_request(request) && !web_sso::is_public_request(deps.public_host.empty() ? std::string_view("\n") : std::string_view(deps.public_host), header);
	const bool get = request.method == "GET";
	const bool post = request.method == "POST";
	if ((post && parts.empty()) || (get && parts.size() == 1)) {
		if (!local) return refuse({403, "local_only", "この操作は Concordia の自宅側 (loopback) からだけ使えます"});
	} else if (!local) {
		const auto bound = key_bound_agent(deps, request);
		if (!bound) {
			if (deps.log) deps.log("instructions: a public request was refused by the intake key");
			return refuse({401, "token_required", "公開経由はヘッダー x-excubitor-token (または Authorization) に指令ブリッジ専用の鍵を付けて呼んでください。 鍵が違うときは Concordia の設定で入れ直した値を使ってください"});
		}
		if (!bound->empty()) {
			//宛先別鍵は束縛先の agent の要求だけに使える。名乗りは poll の query か指令 ID の agent 部分
			std::optional<std::string> claimed;
			if (get && parts.empty()) claimed = lapilli::url::query_get(lapilli::url::parse_query(request.query), "agent");
			else if (post && parts.size() == 2) {
				const auto id_parts = lapilli::text::split(parts[0], ':');
				if (id_parts.size() == 4) claimed = id_parts[1];
			}
			if (!claimed || *claimed != *bound) {
				if (deps.log) deps.log("instructions: a public request claimed an agent outside its bound key");
				return refuse({403, "agent_bound_key_mismatch", "この鍵は別の宛先専用です。宛先ごとの鍵を使ってください"});
			}
		}
	}
	if (request.body.size() > kBodyLimit) return refuse({413, "too_large", "本文は " + std::to_string(kBodyLimit) + " バイト以内にしてください"});
	if (get && parts.empty()) {
		const auto query = read_query(request, false);
		if (query.refusal) return refuse(*query.refusal);
		return json_response(200, Json{{"data", Json{{"instructions", deps.instructions->poll(*query.agent, *query.status, query.limit)}}}});
	}
	if (get && parts.size() == 1 && parts[0] == "history") {
		const auto query = read_query(request, true);
		if (query.refusal) return refuse(*query.refusal);
		return json_response(200, Json{{"data", Json{{"instructions", deps.instructions->history(query.agent, query.status, query.limit)}}}});
	}
	if (get && parts.size() == 1) {
		const auto state = is_instruction_id(parts[0]) ? deps.instructions->state(parts[0]) : std::nullopt;
		return state ? json_response(200, Json{{"data", Json{{"instruction", *state}}}}) : refuse({404, "not_found", kNotFound});
	}
	if (post && parts.size() == 2 && (parts[1] == "ack" || parts[1] == "result")) {
		if (!is_instruction_id(parts[0])) return refuse({404, "not_found", kNotFound});
		return parts[1] == "ack" ? ack(deps, request, parts[0]) : result(deps, request, parts[0]);
	}
	return refuse({404, "not_found", "このパスはありません。 /v1/instructions の決められた口だけが使えます"});
}

} // namespace

std::optional<ServerResponse> handle_instructions(const InstructionRouteDeps& deps, const ServerRequest& request) {
	const auto rest = path_below(request.path, kRoot);
	if (!rest || !deps.instructions || request.path == "/v1/instructions/desk-requests") return std::nullopt;
	ServerResponse response;
	try {
		response = answer(deps, request, std::string(*rest));
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("instructions: request failed: ") + error.what());
		response = refuse({500, "internal_error", "処理できませんでした。 ack / result は同じ内容で再送できます (冪等)。 登録は GET で積まれていないか確かめてから送り直してください"});
	}
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

} // namespace concordia::http
