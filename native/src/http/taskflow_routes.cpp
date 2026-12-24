// Domain: http-interface
#include "http/taskflow_routes.hpp"

#include "actio/failure.hpp"
#include "federation/protocol.hpp"
#include "http/admin_guard.hpp"
#include "http/staff_routes.hpp"
#include "http/zod_check.hpp"
#include "web_sso/policy.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <cmath>
#include <cstdlib>
#include <set>

namespace concordia::http {

using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::string_view kTriageRoot = "/v1/admin/taskflow-triage";
constexpr std::string_view kConfirmationsRoot = "/v1/admin/taskflow-confirmations";
constexpr std::string_view kOverview = "/v1/taskflow/overview";
constexpr std::string_view kCardsRoot = "/v1/control/cards/";
constexpr std::string_view kAnswerSuffix = "/answer";
constexpr std::size_t kSubmitBodyLimit = 128 * 1024;	//TS 版 bodyLimit({ maxSize: 128 * 1024 })
constexpr double kMaxSafeInteger = 9007199254740991.0;

ServerResponse json(int status, const Json& body, bool no_store = true) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	if (no_store) lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse error(int status, const std::string& message, bool no_store = true) {
	Json body = Json::object();
	body["error"] = message;
	return json(status, body, no_store);
}

//Hono の見つからない口 (c.notFound)
ServerResponse not_found() { return ServerResponse::text(404, "404 Not Found"); }

//c.req.query(name) (最初の値。無ければ nullopt)
std::optional<std::string> query(const ServerRequest& request, std::string_view name) {
	return lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
}

//Hono の c.req.param (percent を戻す。戻せない並びはそのまま)
std::string param(std::string_view raw) {
	auto decoded = lapilli::url::decode_uri_component(raw);
	return decoded ? *decoded : std::string(raw);
}

// /^\d{4}-\d{2}-\d{2}$/
bool is_date(std::string_view text) {
	if (text.size() != 10) return false;
	for (std::size_t i = 0; i < text.size(); ++i) {
		const bool dash = i == 4 || i == 7;
		if (dash ? text[i] != '-' : (text[i] < '0' || text[i] > '9')) return false;
	}
	return true;
}

// z.coerce.number().int() に max と下限 (positive は 1 から、nonnegative は 0 から)
std::optional<std::int64_t> coerce_int(std::string_view text, double min, double max) {
	const auto number = js_number(text);
	if (!number || std::trunc(*number) != *number || *number < min || *number > max) return std::nullopt;
	return static_cast<std::int64_t>(*number);
}

bool is_json_content(const ServerRequest& request) {
	//TS 版: content-type の ; より前を trim して小文字が application/json
	const auto type = request.header("content-type");
	if (!type) return false;
	const auto head = lapilli::text::js_trim(type->substr(0, type->find(';')));
	return lapilli::text::ascii_lower(head) == "application/json";
}

bool is_revision(const std::string& text) {
	if (text.size() != 64) return false;
	for (const char c : text) {
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
	}
	return true;
}

//TS 版 Submit (strict) と Decision (action で分ける)。通らなければ nullopt
std::optional<std::vector<taskflow::ConfirmationSelection>> parse_submit(const Json& body) {
	if (!body.is_object()) return std::nullopt;
	for (const auto& [key, value] : body.items()) {
		(void)value;
		if (key != "selections") return std::nullopt;
	}
	const auto selections = body.find("selections");
	if (selections == body.end() || !selections->is_array()) return std::nullopt;
	if (selections->empty() || selections->size() > static_cast<std::size_t>(taskflow::kConfirmationPageSize)) return std::nullopt;
	std::vector<taskflow::ConfirmationSelection> out;
	std::set<std::string> ids;
	for (const auto& item : *selections) {
		if (!item.is_object()) return std::nullopt;
		const auto action = item.find("action");
		if (action == item.end() || !action->is_string()) return std::nullopt;
		const bool confirmed = *action == "confirmed";
		if (!confirmed && *action != "problem") return std::nullopt;
		for (const auto& [key, value] : item.items()) {
			(void)value;
			if (key != "taskId" && key != "revision" && key != "action" && key != "note") return std::nullopt;
		}
		const auto task = item.find("taskId");
		const auto revision = item.find("revision");
		const auto note = item.find("note");
		if (task == item.end() || !task->is_string() || revision == item.end() || !revision->is_string()) return std::nullopt;
		if (note == item.end() || !note->is_string()) return std::nullopt;
		const auto task_id = task->get<std::string>();
		const auto length = lapilli::text::js_length(task_id);
		if (length < 1 || length > 128 || !is_revision(revision->get<std::string>())) return std::nullopt;
		taskflow::ConfirmationSelection selection;
		selection.task_id = task_id;
		selection.revision = revision->get<std::string>();
		if (confirmed) {
			if (!note->get<std::string>().empty()) return std::nullopt;
			selection.action = taskflow::ConfirmationAction::confirmed;
		} else {
			auto trimmed = lapilli::text::js_trim(note->get<std::string>());
			const auto note_length = lapilli::text::js_length(trimmed);
			if (note_length < 1 || note_length > 1000) return std::nullopt;
			selection.action = taskflow::ConfirmationAction::problem;
			selection.note = std::move(trimmed);
		}
		if (!ids.insert(selection.task_id).second) return std::nullopt;
		out.push_back(std::move(selection));
	}
	return out;
}

std::optional<ServerResponse> handle_triage(const TaskflowRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (request.path == kTriageRoot && request.method == "GET") {
		const auto date = query(request, "date");
		if (date && !date->empty() && !is_date(*date)) return error(400, "日付は YYYY-MM-DD で指定してください。");
		const auto report = deps.triage.read(date);
		return report ? json(200, *report) : error(404, "棚卸しの記録がありません。");
	}
	if (request.path == std::string(kTriageRoot) + "/run" && request.method == "POST") {
		if (auto rejected = human_proof(context).rejection) return rejected;
		const auto date = deps.triage.run();
		if (!date) return error(409, "この拠点では棚卸しを実行できません。", false);
		Json body = Json::object();
		body["date"] = *date;
		body["report"] = std::string(kTriageRoot) + "?date=" + *date;
		return json(202, body, false);
	}
	return not_found();
}

std::optional<ServerResponse> handle_confirmations(const TaskflowRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	//:date/projects/:project
	std::optional<std::pair<std::string, std::string>> target;
	if (path.size() > kConfirmationsRoot.size()) {
		const auto rest = path.substr(kConfirmationsRoot.size() + 1);
		const auto first = rest.find('/');
		if (first != std::string_view::npos && rest.substr(first + 1, 9) == "projects/") {
			const auto project = rest.substr(first + 10);
			if (first > 0 && !project.empty() && project.find('/') == std::string_view::npos) {
				target = std::make_pair(param(rest.substr(0, first)), param(project));
			}
		}
	}
	//口の前の守り (TS 版は app.use("*") なので、見つからない口でも先に断る)
	const auto& identity = context.web_identity;
	if (identity ? !web_sso::role_allowed(identity->organization_role) : !is_local_admin(request, context)) {
		return error(403, "管理者のみ確認できます。");
	}
	if (request.method != "GET") {
		const auto host = request.header("host").value_or("localhost");
		const std::string expected = std::string(identity ? "https:" : "http:") + "//" + host;
		if (request.header("sec-fetch-site") != std::optional<std::string>("same-origin") || request.header("origin") != expected) {
			return error(403, "同じオリジンの Web 画面から送信してください。");
		}
	}
	const std::string actor = identity ? "web:" + identity->organization_id + ":" + identity->user_id : "local-admin";
	if (path == kConfirmationsRoot && request.method == "GET") {
		const auto date = query(request, "date");
		if (date && !is_date(*date)) return error(400, "日付は YYYY-MM-DD で指定してください。");
		Json body = Json::object();
		const auto sheet = deps.triage.checksheet(date);
		body["sheet"] = sheet ? *sheet : Json(nullptr);
		return json(200, body);
	}
	if (!target) return not_found();
	const auto& [date, raw_project] = *target;
	const auto project = coerce_int(raw_project, 1, kMaxSafeInteger);
	if (request.method == "GET") {
		const auto raw_page = query(request, "page");
		const auto page = raw_page ? coerce_int(*raw_page, 0, std::floor(kMaxSafeInteger / taskflow::kConfirmationPageSize))
								   : std::optional<std::int64_t>(0);
		if (!is_date(date) || !project || !page) return error(400, "一覧の指定が無効です。");
		const auto items = deps.triage.confirmation_page(date, *project, *page);
		if (!items) return error(404, "プロジェクトの記録がありません。");
		Json body = Json::object();
		body["items"] = *items;
		return json(200, body);
	}
	if (request.method != "POST") return not_found();
	//bodyLimit は Hono の既定の答え (no-store は付かない)
	if (request.body.size() > kSubmitBodyLimit) return ServerResponse::text(413, "Payload Too Large");
	if (!is_json_content(request)) return error(415, "application/json が必要です。");
	const auto parsed = lapilli::json::try_parse(request.body);
	const auto selections = parsed ? parse_submit(*parsed) : std::nullopt;
	if (!is_date(date) || !project || !selections) return error(400, "確認結果の指定が無効です。");
	const auto accepted = deps.triage.submit(date, *project, *selections, actor);
	if (!accepted) return error(409, "この拠点では受け付けられません。");
	Json body = Json::object();
	body["accepted"] = *accepted;
	body["skipped"] = static_cast<std::int64_t>(selections->size()) - *accepted;
	return json(202, body);
}

ServerResponse handle_overview(const TaskflowRouteDeps& deps, const ServerRequest& request) {
	const auto parsed = taskflow::parse_overview_query(request.query);
	if (!parsed.query) return error(400, parsed.error);
	if (!deps.overview) return error(503, "taskflow_unavailable");
	try {
		return json(200, deps.overview(*parsed.query));
	} catch (const std::exception& failure) {
		//TS 版 app.onError
		const auto described = actio::describe_failure(failure.what());
		Json body = Json::object();
		body["error"] = "taskflow_actio_unavailable_or_invalid_scope";
		body["reason"] = described.code;
		return json(described.status, body);
	}
}

//棚卸しのカード (actio-triage:) への答え。他のカードなら nullopt (Nexus の口へ回す)
std::optional<ServerResponse> handle_triage_answer(const TaskflowRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	if (!deps.cards || !deps.runtime) return std::nullopt;
	if (path.rfind(kCardsRoot, 0) != 0 || path.size() <= kCardsRoot.size() + kAnswerSuffix.size()) return std::nullopt;
	if (path.substr(path.size() - kAnswerSuffix.size()) != kAnswerSuffix) return std::nullopt;
	const std::string card_id(path.substr(kCardsRoot.size(), path.size() - kCardsRoot.size() - kAnswerSuffix.size()));
	if (card_id.find('/') != std::string::npos || request.method != "POST") return std::nullopt;
	const auto card = deps.cards->find(card_id);
	if (!card || card->source_kind.rfind(taskflow::kTriageCardSourcePrefix, 0) != 0) return std::nullopt;
	if (!context.viewer.is_admin) {
		//手元の画面からも、管理トークンを付けて答える
		if (is_local_admin(request, context)) return admin_actor_rejection(context.admin_actor);
		return error(403, "管理者のみ回答できます。");
	}
	if (!is_json_content(request)) return error(415, "application/json が必要です。");
	const auto parsed = lapilli::json::try_parse(request.body);
	if (!parsed || !parsed->is_object() || !parsed->contains("answer") || !parsed->at("answer").is_string()) {
		return error(400, "カードの選択肢から回答してください。");
	}
	std::string actor = federation::kAdminTokenActor;
	if (context.web_identity && web_sso::role_allowed(context.web_identity->organization_role)) {
		actor = "web:" + context.web_identity->organization_id + ":" + context.web_identity->user_id;
	}
	const auto text = lapilli::text::js_trim(parsed->at("answer").get<std::string>());
	switch (deps.runtime->answer(*card, text, actor)) {
	case taskflow::AnswerOutcome::not_found:
		return error(404, "質問が見つかりません。");
	case taskflow::AnswerOutcome::already_decided:
		return error(409, card->state == control_cards::CardState::open ? "この整理案は既に処理されています。" : "回答済みです。");
	case taskflow::AnswerOutcome::invalid_option:
		return error(400, "カードの選択肢から回答してください。");
	case taskflow::AnswerOutcome::decided:
		break;
	}
	Json body = Json::object();
	body["ok"] = true;
	body["answer_text"] = text;
	return json(200, body);
}

} // namespace

TaskflowTriageApi triage_api(taskflow::TriageRuntime* runtime) {
	TaskflowTriageApi api;
	api.read = [runtime](const std::optional<std::string>& date) { return runtime ? runtime->read(date) : std::nullopt; };
	api.run = [runtime] { return runtime ? runtime->run() : std::nullopt; };
	api.checksheet = [runtime](const std::optional<std::string>& date) { return runtime ? runtime->checksheet(date) : std::nullopt; };
	api.confirmation_page = [runtime](const std::string& date, std::int64_t project, std::int64_t page) {
		return runtime ? runtime->confirmation_page(date, project, page) : std::nullopt;
	};
	api.submit = [runtime](const std::string& date, std::int64_t project, const std::vector<taskflow::ConfirmationSelection>& selections,
					 const std::string& actor) {
		return runtime ? runtime->submit_confirmations(date, project, selections, actor) : std::nullopt;
	};
	return api;
}

std::optional<double> js_number(std::string_view raw) {
	const auto text = lapilli::text::js_trim(raw);
	if (text.empty()) return 0.0;
	//0x・0o・0b (符号は付けられない)
	if (text.size() > 2 && text[0] == '0') {
		const char kind = static_cast<char>(text[1] | 0x20);
		const int base = kind == 'x' ? 16 : kind == 'o' ? 8 : kind == 'b' ? 2 : 0;
		if (base != 0) {
			double value = 0;
			for (std::size_t i = 2; i < text.size(); ++i) {
				const char c = static_cast<char>(text[i] | 0x20);
				const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 99;
				if (digit >= base) return std::nullopt;
				value = value * base + digit;
			}
			return value;
		}
	}
	std::size_t at = 0;
	if (text[at] == '+' || text[at] == '-') ++at;
	if (text.substr(at) == "Infinity") return text[0] == '-' ? -HUGE_VAL : HUGE_VAL;
	//[digits][.digits][e[+-]digits] (整数部か小数部の少なくとも一方)
	std::size_t digits = 0;
	while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at, ++digits;
	if (at < text.size() && text[at] == '.') {
		++at;
		while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at, ++digits;
	}
	if (digits == 0) return std::nullopt;
	if (at < text.size() && (text[at] == 'e' || text[at] == 'E')) {
		++at;
		if (at < text.size() && (text[at] == '+' || text[at] == '-')) ++at;
		std::size_t exponent = 0;
		while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at, ++exponent;
		if (exponent == 0) return std::nullopt;
	}
	if (at != text.size()) return std::nullopt;
	return std::strtod(text.c_str(), nullptr);
}

bool is_local_admin(const ServerRequest& request, const RequestContext& context) {
	if (context.public_side) return false;
	const auto header = [&request](std::string_view name) { return request.header(name); };
	const std::string host = lapilli::text::ascii_lower(request.header("host").value_or("localhost"));
	//^(?:localhost|127\.0\.0\.1|\[::1\])(?::\d+)?$
	std::string_view name = host;
	if (const auto colon = host.rfind(':'); colon != std::string::npos && host.back() != ']') {
		const std::string_view port = std::string_view(host).substr(colon + 1);
		if (port.empty() || port.find_first_not_of("0123456789") != std::string_view::npos) return false;
		name = std::string_view(host).substr(0, colon);
	}
	if (name != "localhost" && name != "127.0.0.1" && name != "[::1]") return false;
	if (web_sso::is_public_request("invalid.checksheet", header)) return false;
	for (const char* forwarded : {"forwarded", "x-forwarded-for", "x-forwarded-host"}) {
		const auto value = request.header(forwarded);
		if (value && !value->empty()) return false;
	}
	const auto& remote = request.remote_address;
	return remote == "127.0.0.1" || remote == "::1" || remote == "::ffff:127.0.0.1";
}

std::optional<ServerResponse> handle_taskflow(const TaskflowRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	if (path == kTriageRoot || path.rfind(std::string(kTriageRoot) + "/", 0) == 0) return handle_triage(deps, request, context);
	if (path == kConfirmationsRoot || path.rfind(std::string(kConfirmationsRoot) + "/", 0) == 0) {
		return handle_confirmations(deps, request, context);
	}
	if (path == kOverview && request.method == "GET") return handle_overview(deps, request);
	return handle_triage_answer(deps, request, context);
}

} // namespace concordia::http
