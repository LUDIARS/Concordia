// Domain: bug-bounty
#include "bounty/intake_service.hpp"

#include <lapilli/text.hpp>

namespace concordia::bounty {

using lapilli::text::js_length;

namespace {

void check_length(const std::string& what_happened, const std::string& repro_steps) {
	if (js_length(what_happened) > kMaxTextChars || js_length(repro_steps) > kMaxTextChars) throw BountyError("text_too_long");
}

std::string appended(const std::string& current, const std::string& added) {
	if (added.empty()) return current;
	return current.empty() ? added : current + "\n\n[追記]\n" + added;
}

} // namespace

bool IntakeService::is_active_session(const std::string& session_id) const {
	const auto session = ports_.session ? ports_.session(session_id) : std::nullopt;
	return session && session->active;
}

IntakeService::Identity IntakeService::identify(const Actor& actor) const {
	if (!actor.session_id) {
		if (actor.person.company_id && !ports_.company_projects(*actor.person.company_id)) throw BountyError("unknown_company");
		return {actor.person.platform, actor.person.company_id, actor.person, actor.person, ""};
	}
	const auto session = ports_.session ? ports_.session(*actor.session_id) : std::nullopt;
	if (!session || !session->active) throw BountyError("invalid_session");
	return {"session", session->company_id, std::nullopt, session->requester, session->id};
}

Receipt IntakeService::receipt_of(const Json& report) {
	Receipt out;
	out.id = report.at("id").get<std::string>();
	out.status = report.at("status").get<std::string>();
	out.project = org::text_of(report, "project_code");
	out.missing_what_happened = out.status == "needs_info" && misses_what_happened(report.at("what_happened").get<std::string>());
	out.reporter = display_name(report.at("reporter_kind").get<std::string>(), store_.public_name_for(report));
	const auto recipient = org::text_of(report, "recipient_reporter_id");
	out.has_recipient = recipient && store_.reporter(*recipient);
	if (const auto event_id = org::text_of(report, "event_id")) {
		const auto event = store_.event(*event_id);
		out.event.emplace(*event_id, event ? event->fields.title : "");
	}
	return out;
}

Receipt IntakeService::submit(const Submission& input) {
	const auto actor = identify(input.actor);
	const auto fields = normalize_intake(input.project, input.what_happened, input.repro_steps);
	check_length(fields.what_happened, fields.repro_steps);
	const auto key = intake_key(actor.platform, input.client_key, actor.session_id, fields);
	if (!key) throw BountyError("client_key_required");
	//応答が失われた再送は、何も書かず同じ報告を返す
	if (const auto resent = store_.report_by_key(*key)) return receipt_of(*resent);
	CompanyProjects company;
	if (actor.company_id) company = ports_.company_projects(*actor.company_id).value_or(std::vector<std::string>{});
	const auto project = resolve_project(fields.project, ports_.projects(), company);
	const auto now = store_.now();
	const auto event = match_event(store_.open_events(now), project, actor.platform, input.event_id, now);

	std::optional<std::string> person_id;
	if (actor.person) {
		const auto name = normalize_public_name(input.public_name);
		person_id = store_.ensure_reporter(*actor.person, now).at("id").get<std::string>();
		if (name) store_.set_public_name(*actor.person, name, now);
	}
	const auto recipient = actor.recipient ? store_.ensure_reporter(*actor.recipient, now).at("id") : Json(nullptr);
	const auto reply_ref = actor.session_id.empty() ? input.reply_to : Json{{"session_id", actor.session_id}};
	const Json row{{"subsidiary_id", org::or_null(actor.company_id)}, {"project_code", project ? Json(project->code) : Json(nullptr)}, {"reporter_kind", person_id ? "person" : "session"},
		{"reporter_id", org::or_null(person_id)}, {"reporter_session_id", actor.session_id.empty() ? Json(nullptr) : Json(actor.session_id)}, {"recipient_reporter_id", recipient},
		{"what_happened", fields.what_happened}, {"repro_steps", fields.repro_steps}, {"intake_platform", actor.platform}, {"intake_key", *key},
		{"intake_ref_json", lapilli::json::stringify(reply_ref)}, {"status", misses_what_happened(fields.what_happened) ? "needs_info" : "received"},
		{"event_id", event ? Json(event->id) : Json(nullptr)}};
	const auto saved = store_.create_report(row, person_id ? "human" : "ai", person_id ? person_id : std::optional(actor.session_id), now);
	auto receipt = receipt_of(saved.row);
	receipt.created = saved.created;
	return receipt;
}

IntakeService::OwnReport IntakeService::own_report(const std::string& report_id, const Actor& actor_input, const char* to, const char* wrong_state) {
	const auto actor = identify(actor_input);
	auto report = store_.report(report_id);
	if (!report) throw BountyError("report_not_found");
	const bool by_session = !actor.session_id.empty();
	std::string id = actor.session_id;
	if (!by_session) {
		//台帳に行の無い人は、どの報告の報告者でもない
		const auto person = store_.reporter_by_key(*actor.person);
		if (!person) throw BountyError("not_reporter");
		id = person->at("id").get<std::string>();
	}
	const bool mine = report->at("reporter_kind") == (by_session ? "session" : "person") && org::text_of(*report, by_session ? "reporter_session_id" : "reporter_id") == id;
	if (!mine) throw BountyError("not_reporter");
	const auto status = report->at("status").get<std::string>();
	if (status != "received" && status != "needs_info") throw BountyError("already_decided");
	if (!can_move(status, to)) throw BountyError(wrong_state);
	return {std::move(*report), by_session ? "ai" : "human", id};
}

Receipt IntakeService::moved(const OwnReport& own, const char* to, const Json& patch, const char* kind, std::int64_t now) {
	//先を越された = 判断の後に仕分けの結果などが入った。上書きしない
	if (!store_.move(own.report, to, patch, {kind, own.actor_kind, own.actor_id}, now)) throw BountyError("state_changed");
	return receipt_of(store_.report(own.report.at("id").get<std::string>()).value());
}

Receipt IntakeService::withdraw(const std::string& report_id, const Actor& actor) {
	const auto own = own_report(report_id, actor, "withdrawn", "already_decided");
	const auto now = store_.now();
	return moved(own, "withdrawn", Json{{"withdrawn_at", now}}, "withdrawn", now);
}

Receipt IntakeService::amend(const std::string& report_id, const Actor& actor, const std::string& what_happened, const std::string& repro_steps) {
	const auto own = own_report(report_id, actor, "received", "not_awaiting_info");
	const auto added = normalize_intake(std::nullopt, what_happened, repro_steps);
	if (added.what_happened.empty() && added.repro_steps.empty()) throw BountyError("amendment_empty");
	const auto what = appended(own.report.at("what_happened").get<std::string>(), added.what_happened);
	const auto steps = appended(own.report.at("repro_steps").get<std::string>(), added.repro_steps);
	check_length(what, steps);
	//「何が起きたか」が埋まらない追記では仕分けへ戻せない
	if (misses_what_happened(what)) throw BountyError("amendment_empty");
	return moved(own, "received", Json{{"what_happened", what}, {"repro_steps", steps}}, "amended", store_.now());
}

std::optional<std::string> IntakeService::set_public_name(const PersonKey& person, const std::optional<std::string>& name) {
	if (person.company_id && !ports_.company_projects(*person.company_id)) throw BountyError("unknown_company");
	const auto wanted = normalize_public_name(name);
	return org::text_of(store_.set_public_name(person, wanted, store_.now()), "public_name");
}

} // namespace concordia::bounty
