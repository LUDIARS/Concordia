// Domain: http-interface
#include "http/bounty_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/taskflow_routes.hpp"
#include "http/zod_schema.hpp"
#include "notify/discord_rest.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <map>

namespace concordia::http {

using bounty::BountyError;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr const char* kAdminActor = "webui-admin";
constexpr const char* kOperatorHeader = "x-concordia-bounty-operator";
constexpr std::size_t kMinKeyChars = 16;
constexpr std::int64_t kMaxPage = 100;
constexpr std::int64_t kMaxPublicReports = 200;

//---- 入力の形

zod::Type id_type() { return zod::string().trim().min(1).max(200); }
zod::Type company_type() { return zod::string().trim().min(1).max(120).nullable().optional(); }
zod::Type person_type() { return zod::object({{"user_id", id_type()}, {"subsidiary_id", company_type()}}).strict(); }

zod::ObjectType with_actor(const zod::ObjectType::Shape& more) {
	return zod::object({{"session_id", id_type().optional()}, {"platform", zod::enumeration({"discord", "session", "cocoiru"}).optional()}, {"actor", person_type().optional()}}).extend(more).strict();
}
zod::Type body_text() { return zod::string().max(bounty::kMaxTextChars).optional(); }
zod::Type reason_type() { return zod::string().max(bounty::kMaxReasonChars); }
zod::Type duplicate_type() { return id_type().nullable().optional(); }

const zod::Type& report_schema() {
	static const zod::Type kSchema = [] {
		const auto snowflake = zod::string().regex(notify::is_snowflake).optional();
		const auto reply_to = zod::object({{"guild_id", snowflake}, {"channel_id", snowflake}, {"notify_ref", id_type().optional()}}).strict();
		return with_actor({{"client_key", id_type().optional()}, {"project", zod::string().trim().max(64).nullable().optional()}, {"what_happened", body_text()}, {"repro_steps", body_text()},
			{"public_name", zod::string().max(200).nullable().optional()}, {"event_id", zod::string().trim().min(1).max(100).nullable().optional()}, {"reply_to", reply_to.optional()}});
	}();
	return kSchema;
}
const zod::Type& change_schema() {
	static const zod::Type kSchema = with_actor({});
	return kSchema;
}
const zod::Type& amend_schema() {
	static const zod::Type kSchema = with_actor({{"what_happened", body_text()}, {"repro_steps", body_text()}});
	return kSchema;
}
const zod::Type& appeal_schema() {
	static const zod::Type kSchema = with_actor({{"reason", reason_type()}});
	return kSchema;
}
const zod::Type& public_name_schema() {
	static const zod::Type kSchema =
		zod::object({{"platform", zod::enumeration({"discord", "cocoiru"})}, {"actor", person_type()}, {"public_name", zod::string().max(200).nullable()}}).strict();
	return kSchema;
}
const zod::Type& judgement_schema() {
	static const zod::Type kSchema = zod::object({{"verdict", zod::enumeration({"accepted", "duplicate", "rejected", "needs_info"}).optional()},
		{"severity", zod::enumeration({"s1", "s2", "s3", "s4"}).nullable().optional()}, {"self_inflicted", zod::boolean().optional()}, {"duplicate_of", duplicate_type()},
		{"reason", reason_type()}}).strict();
	return kSchema;
}
const zod::Type& appeal_decision_schema() {
	static const zod::Type kSchema = zod::object({{"uphold", zod::boolean()}, {"verdict", zod::enumeration({"accepted", "duplicate", "rejected"}).optional()},
		{"duplicate_of", duplicate_type()}, {"reason", reason_type()}}).strict();
	return kSchema;
}
const zod::Type& close_schema() {
	static const zod::Type kSchema = zod::object({{"evidence", reason_type()}}).strict();
	return kSchema;
}
const zod::Type& key_schema() {
	static const zod::Type kSchema = zod::object({{"key", zod::string().max(500).nullable()}}).strict();
	return kSchema;
}
zod::Type event_schema(bool partial) {
	const auto field = [&](const zod::Type& type) { return partial ? type.optional() : type; };
	const auto time = zod::number().integer().positive();
	const auto channels = zod::array(zod::enumeration(bounty::event_channels()), std::nullopt, bounty::event_channels().size());
	return zod::object({{"title", field(zod::string().max(bounty::kMaxEventTitle * 2))}, {"starts_at", field(time)}, {"ends_at", field(time)},
		{"projects", field(zod::array(zod::string().max(64), std::nullopt, bounty::kMaxEventProjects * 2))}, {"channels", field(channels)},
		{"guidance", zod::string().max(bounty::kMaxEventGuidance * 2).optional()}}).strict();
}

std::optional<Json> parsed(const zod::Type& schema, const ServerRequest& request) {
	const auto body = lapilli::json::try_parse(request.body).value_or(Json(nullptr));
	auto outcome = schema.parse(body);
	return outcome.ok() ? std::move(outcome.value) : std::nullopt;
}

std::string text(const Json& body, const char* name) { return org::text_of(body, name).value_or(""); }

//---- 断り

//explained なら、報告する人に分かる理由を添える
ServerResponse refusal(const BountyError& error, bool explained) {
	static const std::map<std::string, int> kStatus = {{"invalid_session", 403}, {"project_outside_company_scope", 403}, {"not_reporter", 403}, {"report_not_found", 404}, {"event_not_found", 404},
		{"already_decided", 409}, {"not_awaiting_info", 409}, {"state_changed", 409}, {"not_appealable", 409}, {"appeal_used", 409}, {"not_closable", 409}, {"not_accepted", 409},
		{"task_exists", 409}, {"no_pending_appeal", 409}, {"transition_not_allowed", 409}, {"event_projects_reduced", 409}, {"event_started", 409}, {"event_ended", 409}, {"secret_box_unavailable", 503}};
	static const std::map<std::string, std::string> kReasons = {
		{"invalid_session", "有効なセッションからの報告ではありません。"},
		{"unknown_company", "操作者の所属会社が登録にありません。"},
		{"client_key_required", "この受付口は冪等キー (client_key) が必要です。"},
		{"text_too_long", "本文は 4000 文字までです。"},
		{"unknown_project", "対象プロジェクトのコードが project registry にありません。分からない場合は project を空にしてください。"},
		{"project_outside_company_scope", "この会社の関係プロジェクトではないため、対象にできません。"},
		{"public_name_invalid", "公開名は 32 文字までで、@ や < > ` 、リンク、改行を含められません。"},
		{"event_not_applicable", "指定した企画は開催中でないか、この対象プロジェクト・受付口を対象にしていません。event_id を外せば企画なしで受け付けます。"},
	};
	const auto status = kStatus.find(error.code);
	const auto reason = kReasons.find(error.code);
	Json body{{"error", error.code}};
	if (explained && reason != kReasons.end()) body["reason"] = reason->second;
	return json_response(status == kStatus.end() ? 400 : status->second, body);
}

ServerResponse ok(Json more = Json::object()) {
	Json body{{"ok", true}};
	body.update(more);
	return json_response(200, body);
}

//---- 報告する側

//報告する人を読む。読めなければ invalid_actor、名乗る資格が無ければ応答で断る
struct ActorResult {
	bounty::Actor actor;
	std::optional<ServerResponse> refused;
};
std::optional<ServerResponse> operator_refusal(const BountyRouteDeps& deps, const ServerRequest& request, const std::string& platform) {
	//Discord の報告は同じプログラムの Bot が受けるので、HTTP から人を名乗れるのは Cocoiru だけ
	if (platform == "cocoiru" && bounty::same_key(deps.cocoiru_key(), request.header(kOperatorHeader))) return std::nullopt;
	return json_response(403, Json{{"error", "operator_unauthorized"}, {"reason", "人の名前での操作は Bot と Cocoiru の経路だけが行えます。"}});
}
ActorResult read_actor(const BountyRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const Json& body) {
	const auto session = org::text_of(body, "session_id");
	const auto platform = text(body, "platform");
	if (session) {
		if (body.contains("actor") || (!platform.empty() && platform != "session")) return {{}, error_response(400, "invalid_actor")};
		return {{session, {}}, viewer_rejection(request, context)};
	}
	const auto user = body.contains("actor") ? text(body.at("actor"), "user_id") : "";
	if (user.empty() || platform.empty() || platform == "session" || (platform == "discord" && !notify::is_snowflake(user))) return {{}, error_response(400, "invalid_actor")};
	return {{std::nullopt, {org::text_of(body.at("actor"), "subsidiary_id"), platform, user}}, operator_refusal(deps, request, platform)};
}

Json receipt_body(const bounty::Receipt& receipt) {
	const auto event = receipt.event ? Json{{"id", receipt.event->first}, {"title", receipt.event->second}} : Json(nullptr);
	return Json{{"report_id", receipt.id}, {"status", receipt.status}, {"project", org::or_null(receipt.project)},
		{"missing", receipt.missing_what_happened ? Json::array({"what_happened"}) : Json::array()}, {"reporter", receipt.reporter}, {"has_recipient", receipt.has_recipient}, {"event", event}};
}

ServerResponse submit(const BountyRouteDeps& deps, const bounty::Actor& actor, const Json& body) {
	bounty::Submission input;
	input.actor = actor;
	input.client_key = text(body, "client_key");
	input.project = org::text_of(body, "project");
	input.what_happened = text(body, "what_happened");
	input.repro_steps = text(body, "repro_steps");
	input.public_name = org::text_of(body, "public_name");
	if (body.contains("reply_to")) input.reply_to = body.at("reply_to");
	input.event_id = org::text_of(body, "event_id");
	const auto receipt = deps.bounty->intake.submit(input);
	auto out = receipt_body(receipt);
	out["created"] = receipt.created;
	std::string message = receipt.missing_what_happened ? "受け付けましたが、何が起きたかが書かれていません。追記してください。" : "受け付けました。仕分け結果はこの受付口へ返します。";
	if (receipt.event) message += "バグバウンティ企画「" + bounty::inert_text(receipt.event->second, bounty::kMaxEventTitle) + "」の報告として扱います。";
	out["message"] = message;
	return json_response(receipt.created ? 201 : 200, out);
}

ServerResponse rename(const BountyRouteDeps& deps, const ServerRequest& request) {
	const auto body = parsed(public_name_schema(), request);
	if (!body) return error_response(400, "invalid_public_name_request");
	const auto platform = text(*body, "platform");
	const auto user = text(body->at("actor"), "user_id");
	if (platform == "discord" && !notify::is_snowflake(user)) return error_response(400, "invalid_actor");
	if (auto refused = operator_refusal(deps, request, platform)) return std::move(*refused);
	const auto name = deps.bounty->intake.set_public_name({org::text_of(body->at("actor"), "subsidiary_id"), platform, user}, org::text_of(*body, "public_name"));
	return json_response(200, Json{{"public_name", org::or_null(name)}, {"display", bounty::display_name("person", name)}});
}

//action は空 (新しい報告)・withdraw・amend・appeal
ServerResponse reporter_action(const BountyRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& id, const std::string& action) {
	const auto& schema = action.empty() ? report_schema() : action == "withdraw" ? change_schema() : action == "amend" ? amend_schema() : appeal_schema();
	const auto body = parsed(schema, request);
	if (!body) return error_response(400, action.empty() ? "invalid_report" : action == "withdraw" ? "invalid_actor" : action == "amend" ? "invalid_amendment" : "invalid_appeal");
	auto [actor, refused] = read_actor(deps, request, context, *body);
	if (refused) return std::move(*refused);
	auto& bounty = *deps.bounty;
	if (action.empty()) return submit(deps, actor, *body);
	if (action == "withdraw") return json_response(200, receipt_body(bounty.intake.withdraw(id, actor)));
	if (action == "amend") return json_response(200, receipt_body(bounty.intake.amend(id, actor, text(*body, "what_happened"), text(*body, "repro_steps"))));
	if (actor.session_id && !bounty.intake.is_active_session(*actor.session_id)) throw BountyError("not_reporter");
	bounty.judgement.appeal(id, actor.session_id, actor.person, text(*body, "reason"));
	return ok();
}

//---- 管理の画面

std::optional<std::string> person_label(bounty::Store& store, const std::optional<std::string>& id) {
	const auto row = id ? store.reporter(*id) : std::nullopt;
	if (!row) return std::nullopt;
	const auto company = text(*row, "subsidiary_id");
	return bounty::display_name("person", org::text_of(*row, "public_name")) + " (" + text(*row, "platform") + ":" + text(*row, "platform_user_id") + " @" + (company.empty() ? "本社" : company) + ")";
}

Json attention(const Json& row) {
	if (!row.at("appeal_requested_at").is_null() && row.at("appeal_decided_at").is_null()) return "再審の決定待ち";
	if (!row.at("triage_escalated_at").is_null() && row.at("status") == "received") return "仕分けの失敗 (権限者の判定待ち)";
	if (!text(row, "actio_task_error").empty() && row.at("status") == "accepted") return "Actio タスク作成の失敗";
	return nullptr;
}

Json summary_of(bounty::Store& store, const Json& row) {
	const auto reporter = row.at("reporter_kind") == "session" ? "セッション " + org::text_of(row, "reporter_session_id").value_or("?")
																 : person_label(store, org::text_of(row, "reporter_id")).value_or("(不明)");
	return Json{{"id", row.at("id")}, {"status", row.at("status")}, {"project", row.at("project_code")}, {"company", row.at("subsidiary_id")}, {"severity", row.at("severity")},
		{"verdict", row.at("verdict")}, {"reporter", reporter}, {"recipient", org::or_null(person_label(store, org::text_of(row, "recipient_reporter_id")))},
		{"actio_task_ref", row.at("actio_task_ref")}, {"actio_task_error", row.at("actio_task_error")}, {"fix_pr", row.at("fix_pr")}, {"deployed_at", row.at("deployed_at")},
		{"received_at", row.at("received_at")}, {"public_title", row.at("public_title")}, {"needs_attention", attention(row)}, {"event_id", row.at("event_id")}};
}

Json detail_of(bounty::Store& store, const Json& row) {
	const auto flag = [&](const char* column) { return row.at(column).is_null() ? Json(nullptr) : Json(row.at(column) == 1); };
	auto out = summary_of(store, row);
	out.update(Json{{"what_happened", row.at("what_happened")}, {"repro_steps", row.at("repro_steps")}, {"intake_platform", row.at("intake_platform")},
		{"verdict_reason", row.at("verdict_reason")}, {"sensitive", row.at("sensitive") == 1}, {"self_inflicted", flag("self_inflicted")}, {"hotfix_eligible", flag("hotfix_eligible")},
		{"duplicate_of", row.at("duplicate_of")}, {"public_summary", row.at("public_summary")},
		{"deploy", Json{{"code", row.at("deploy_code")}, {"hash", row.at("deploy_hash")}, {"evidence", row.at("close_evidence")}, {"closed_by", row.at("closed_by")}}},
		{"triage", Json{{"run_id", row.at("triage_run_id")}, {"failures", row.at("triage_failures")}, {"escalated_at", row.at("triage_escalated_at")}, {"triaged_at", row.at("triaged_at")}}},
		{"appeal", Json{{"requested_at", row.at("appeal_requested_at")}, {"reason", row.at("appeal_reason")}, {"decided_at", row.at("appeal_decided_at")}}},
		{"hotfix", Json{{"run_id", row.at("hotfix_run_id")}, {"started_at", row.at("hotfix_started_at")}}}, {"events", store.history(row.at("id").get<std::string>())}});
	return out;
}

class Query {
public:
	explicit Query(const ServerRequest& request) : values_(lapilli::url::parse_query(request.query)) {}
	[[nodiscard]] std::string text(const char* name) const { return lapilli::url::query_get(values_, name).value_or(""); }
	//空は絞らない。none の名前は「無い物」
	[[nodiscard]] std::optional<std::string> filter(const char* name, const std::string& none = "") const {
		const auto value = text(name);
		if (value.empty()) return std::nullopt;
		return !none.empty() && value == none ? "" : value;
	}
	//読めない値と 0 は fallback
	[[nodiscard]] std::int64_t number(const char* name, std::int64_t fallback) const {
		const auto value = js_number(text(name)).value_or(0);
		return value == 0 || value != value ? fallback : static_cast<std::int64_t>(std::clamp(value, -1e15, 1e15));
	}

private:
	decltype(lapilli::url::parse_query("")) values_;
};

ServerResponse list_reports(const BountyRouteDeps& deps, const ServerRequest& request) {
	const Query query(request);
	const auto status = query.filter("status");
	if (status && !bounty::is_status(*status)) return json_response(400, Json{{"error", "invalid_status"}, {"allowed", bounty::statuses()}});
	const auto limit = std::clamp<std::int64_t>(query.number("limit", 50), 1, kMaxPage);
	const auto offset = std::max<std::int64_t>(0, query.number("offset", 0));
	auto& store = deps.bounty->store;
	const auto page = store.list({status, query.filter("project"), query.filter("company", "hq"), query.filter("event", "none")}, limit, offset);
	Json rows = Json::array();
	for (const auto& row : page.rows) rows.push_back(summary_of(store, row));
	return json_response(200, Json{{"reports", rows}, {"total", page.total}, {"limit", limit}, {"offset", offset}, {"hotfix_daily_limit", deps.hotfix_daily_limit()}});
}

ServerResponse one_report(const BountyRouteDeps& deps, const std::string& id) {
	const auto row = deps.bounty->store.report(id);
	if (!row) return error_response(404, "report_not_found");
	return json_response(200, Json{{"report", detail_of(deps.bounty->store, *row)}});
}

//---- 公開

bool is_project_code(const std::string& code) {
	const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
	return !code.empty() && code.size() <= 32 && letter(code[0]) && std::all_of(code.begin(), code.end(), [&](char c) { return letter(c) || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
}

ServerResponse public_reports(const BountyRouteDeps& deps, const ServerRequest& request) {
	const auto code = Query(request).text("project");
	if (!is_project_code(code)) return error_response(400, "invalid_project");
	const auto projects = deps.public_projects();
	//未登録・非公開のプロジェクトは、存在を区別せず空で返す
	const bool open = std::any_of(projects.begin(), projects.end(), [&](const bounty::Project& project) { return project.code == code; });
	Json rows = Json::array();
	auto& store = deps.bounty->store;
	for (const auto& row : open ? store.accepted_for_project(code, kMaxPublicReports) : std::vector<Json>{}) {
		if (bounty::may_publish(open, row)) rows.push_back(bounty::public_report(row, bounty::display_name(text(row, "reporter_kind"), store.public_name_for(row))));
	}
	return json_response(200, Json{{"project", code}, {"reports", rows}});
}

ServerResponse public_projects(const BountyRouteDeps& deps) {
	Json rows = Json::array();
	for (const auto& project : deps.public_projects()) rows.push_back(Json{{"code", project.code}, {"project", project.project}});
	return json_response(200, Json{{"projects", rows}});
}

//---- 権限者

ServerResponse judge(bounty::Bounty& bounty, const ServerRequest& request, const std::string& id) {
	const auto body = parsed(judgement_schema(), request);
	if (!body) return error_response(400, "invalid_judgement");
	bounty::JudgementChange change{org::text_of(*body, "verdict"), std::nullopt, std::nullopt, org::text_of(*body, "duplicate_of"), text(*body, "reason")};
	if (body->contains("severity")) change.severity = body->at("severity");
	if (body->contains("self_inflicted")) change.self_inflicted = body->at("self_inflicted") == true;
	bounty.judgement.change(id, kAdminActor, change);
	return ok();
}

ServerResponse decide_appeal(bounty::Bounty& bounty, const ServerRequest& request, const std::string& id) {
	const auto body = parsed(appeal_decision_schema(), request);
	if (!body) return error_response(400, "invalid_appeal_decision");
	std::optional<bounty::JudgementChange> change;
	if (body->contains("verdict")) change = {org::text_of(*body, "verdict"), std::nullopt, std::nullopt, org::text_of(*body, "duplicate_of"), ""};
	bounty.judgement.decide_appeal(id, kAdminActor, body->at("uphold") == true, change, text(*body, "reason"));
	return ok();
}

ServerResponse admin_report_action(bounty::Bounty& bounty, const ServerRequest& request, const std::string& id, const std::string& action) {
	if (action == "judgement") return judge(bounty, request, id);
	if (action == "appeal-decision") return decide_appeal(bounty, request, id);
	if (action == "retry-task") return ok(Json{{"created", bounty.fix.retry_task(id)}});
	const auto body = parsed(close_schema(), request);
	if (!body) return error_response(400, "invalid_close");
	bounty.close.close(id, kAdminActor, text(*body, "evidence"));
	return ok();
}

ServerResponse cocoiru_key(const BountyRouteDeps& deps, const ServerRequest& request) {
	if (!is_read(request)) {
		const auto body = parsed(key_schema(), request);
		if (!body) return error_response(400, "invalid_cocoiru_key");
		const auto key = lapilli::text::js_trim(text(*body, "key"));
		if (!key.empty() && lapilli::text::js_length(key) < kMinKeyChars) return error_response(400, "cocoiru_key_too_short");
		deps.set_cocoiru_key(key.empty() ? std::nullopt : std::optional(key));
	}
	return json_response(200, Json{{"configured", deps.cocoiru_key().has_value()}});
}

bounty::EventDraft draft_of(const Json& body) {
	bounty::EventDraft out;
	out.title = org::text_of(body, "title");
	out.guidance = org::text_of(body, "guidance");
	if (body.contains("starts_at")) out.starts_at = body.at("starts_at").get<std::int64_t>();
	if (body.contains("ends_at")) out.ends_at = body.at("ends_at").get<std::int64_t>();
	if (body.contains("projects")) out.projects = body.at("projects").get<std::vector<std::string>>();
	if (body.contains("channels")) out.channels = body.at("channels").get<std::vector<std::string>>();
	return out;
}

ServerResponse event_action(bounty::Bounty& bounty, const ServerRequest& request, const std::vector<std::string>& parts) {
	if (parts.size() == 3) return json_response(200, Json{{"event", bounty.events.end_early(parts[1], kAdminActor)}});
	static const zod::Type kNew = event_schema(false);
	static const zod::Type kPatch = event_schema(true);
	const bool creating = parts.size() == 1;
	const auto body = parsed(creating ? kNew : kPatch, request);
	if (!body) return error_response(400, "invalid_event");
	if (creating) return json_response(201, Json{{"event", bounty.events.create(draft_of(*body), kAdminActor)}});
	return json_response(200, Json{{"event", bounty.events.update(parts[1], draft_of(*body))}});
}

//---- 振り分け

//「方法 道の形」。: は 1 区切り
std::string shape_of(const ServerRequest& request, const std::vector<std::string>& parts) {
	std::string out = is_read(request) ? "GET" : request.method;
	for (std::size_t i = 0; i < parts.size(); ++i) out += i == 0 ? " " + parts[0] : i == 1 && parts[0] != "reporters" ? "/:" : "/" + parts[i];
	return out;
}

std::optional<ServerResponse> guarded(const BountyRouteDeps& deps, bool writing) {
	if (!deps.bounty) return error_response(503, "bounty_unavailable");
	if (writing && !deps.write_enabled) return error_response(503, "bounty_disabled");
	return std::nullopt;
}

template <class Run>
ServerResponse answered(const BountyRouteDeps& deps, bool writing, Run&& run, bool explained = true) {
	if (auto refused = guarded(deps, writing)) return std::move(*refused);
	try {
		return run();
	} catch (const BountyError& error) {
		return refusal(error, explained);
	}
}

std::optional<ServerResponse> open_routes(const BountyRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	const auto shape = shape_of(request, parts);
	if (shape == "GET public-reports") return answered(deps, false, [&] { return public_reports(deps, request); });
	if (shape == "GET reports" || shape == "GET reports/:" || shape == "GET events") {
		if (auto rejected = viewer_rejection(request, context)) return rejected;
		return answered(deps, false, [&] {
			if (parts[0] == "events") return json_response(200, Json{{"events", deps.bounty->events.list()}});
			return parts.size() == 1 ? list_reports(deps, request) : one_report(deps, parts[1]);
		});
	}
	if (shape == "POST reporters/public-name") return answered(deps, true, [&] { return rename(deps, request); });
	if (shape != "POST reports" && shape != "POST reports/:/withdraw" && shape != "POST reports/:/amend" && shape != "POST reports/:/appeal") return std::nullopt;
	return answered(deps, true, [&] { return reporter_action(deps, request, context, parts.size() == 1 ? "" : parts[1], parts.size() == 1 ? "" : parts[2]); });
}

std::optional<ServerResponse> admin_routes(const BountyRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	const auto shape = shape_of(request, parts);
	const bool key = shape == "GET cocoiru-key" || shape == "PUT cocoiru-key";
	const bool report = shape == "POST reports/:/judgement" || shape == "POST reports/:/appeal-decision" || shape == "POST reports/:/retry-task" || shape == "POST reports/:/close";
	if (!key && !report && shape != "POST events" && shape != "PATCH events/:" && shape != "POST events/:/end") return std::nullopt;
	if (auto rejected = admin_rejection(request, context)) return rejected;
	return answered(deps, !is_read(request), [&] {
		if (key) return cocoiru_key(deps, request);
		return report ? admin_report_action(*deps.bounty, request, parts[1], parts[2]) : event_action(*deps.bounty, request, parts);
	}, false);
}

} // namespace

//判定と報告は、Actio や通知先の答えを待つ
bool bounty_routes_need_lane(const ServerRequest& request) {
	return !is_read(request) && (path_below(request.path, "/v1/admin/bounty") || path_below(request.path, "/v1/bounty"));
}

std::optional<ServerResponse> handle_bounty(const BountyRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (request.path == "/v1/projects/public-issues" && is_read(request)) return answered(deps, false, [&] { return public_projects(deps); });
	if (const auto rest = path_below(request.path, "/v1/admin/bounty")) return admin_routes(deps, request, context, path_segments(*rest));
	if (const auto rest = path_below(request.path, "/v1/bounty")) return open_routes(deps, request, context, path_segments(*rest));
	return std::nullopt;
}

} // namespace concordia::http
