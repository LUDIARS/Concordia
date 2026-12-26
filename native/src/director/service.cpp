// Domain: director-patrol
// Director の記録と遷移。説明は service.hpp。
#include "director/service.hpp"

#include "director/patrol.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::director {

namespace {

Json optional_text(const Json& input, const char* key) { return input.contains(key) ? input.at(key) : Json(nullptr); }
bool closed(const Json& step) { return step.at("status") == Json("completed") || step.at("status") == Json("cancelled"); }

const Json* plan_step(const std::vector<Json>& steps) {
	const auto it = std::find_if(steps.begin(), steps.end(), [](const Json& step) { return step.at("kind") == Json("plan"); });
	return it == steps.end() ? nullptr : &*it;
}

} // namespace

bool can_transition(const std::string& from, const std::string& to) {
	if (from == to) return true;
	const bool finish = to == "completed" || to == "cancelled";
	if (from == "pending") return finish || to == "active" || to == "blocked";	//見回りの外で終わった作業は、進行中を通さず完了にできる
	if (from == "active") return finish || to == "blocked";
	if (from == "blocked") return finish || to == "active";
	return false;
}

std::optional<std::string> markdown_section(const std::string& markdown, const std::string& heading) {
	const auto starts = [](const std::string& line) { return line == "##" || line.starts_with("## ") || line.starts_with("##\t"); };
	std::vector<std::string> body;
	bool inside = false;
	for (auto line : lapilli::text::split(markdown, '\n')) {
		if (line.ends_with('\r')) line.pop_back();
		if (inside) {
			if (starts(line)) break;
			body.push_back(std::move(line));
			continue;
		}
		if (!starts(line) || line.size() < 3) continue;
		const auto from = line.find_first_not_of(" \t", 2);
		const auto to = line.find_last_not_of(" \t");
		inside = from != std::string::npos && line.substr(from, to - from + 1) == heading;
	}
	const auto content = lapilli::text::js_trim(lapilli::text::js_join(body, "\n"));
	return content.empty() ? std::nullopt : std::optional(content);
}

Json Service::step_row(const std::string& case_id, const Json& input, std::int64_t sequence, std::int64_t now) const {
	Json out{{"id", clock_.id("dst_")}, {"case_id", case_id}, {"sequence", sequence}, {"kind", input.at("kind")}, {"title", input.at("title")}, {"status", "pending"}};
	for (const char* key : {"task_path", "delegation_run_id", "local_pr_id", "confirm_run_id", "handoff_note"}) out[key] = optional_text(input, key);
	out["created_at"] = now;
	out["updated_at"] = now;
	return out;
}

Json Service::create_case(const Json& input) {
	const auto now = clock_.now_ms();
	const auto id = clock_.id("dir_");
	std::vector<Json> steps;
	for (const auto& step : input.at("steps")) steps.push_back(step_row(id, step, static_cast<std::int64_t>(steps.size()) + 1, now));
	const Json row{{"id", id}, {"title", input.at("title")}, {"goal", input.at("goal")}, {"project", input.at("project")}, {"session_id", optional_text(input, "session_id")},
		{"team_id", optional_text(input, "team_id")}, {"created_at", now}, {"updated_at", now}};
	store_.write([&](org::Tx& tx) {
		insert_case(tx, row, steps);
		return true;
	});
	return Json{{"case", row}, {"steps", steps}, {"decisions", Json::array()}};
}

std::optional<Json> Service::get_case(const std::string& id) {
	return store_.read([&](org::Tx& tx) -> std::optional<Json> {
		const auto row = find_case(tx, id);
		if (!row) return std::nullopt;
		return Json{{"case", *row}, {"steps", list_steps(tx, id)}, {"decisions", list_decisions(tx, id)}};
	});
}

Json Service::list_cases(const std::optional<std::string>& team_id, std::int64_t limit) {
	return store_.read([&](org::Tx& tx) { return cases_with_steps(tx, team_id, limit); });
}

Json Service::issue_signals(const std::string& team_id, double days) {
	const auto now = clock_.now_ms();
	Json out{{"team_id", team_id}, {"days", days}, {"generated_at", now}};
	out.update(store_.read([&](org::Tx& tx) { return director::issue_signals(tx, team_id, days, now, kMaxRunsPerCase); }));
	return out;
}

Json Service::append_step(const std::string& case_id, const Json& input) {
	auto step = store_.write([&](org::Tx& tx) { return director::append_step(tx, step_row(case_id, input, 0, clock_.now_ms())); });
	if (!step) throw NotFound("director case not found");
	return *step;
}

Json Service::require_step(org::Tx& tx, const std::string& case_id, const std::string& step_id) const {
	if (!find_case(tx, case_id)) throw NotFound("director case not found");
	auto step = find_step(tx, step_id);
	if (!step || step->at("case_id") != Json(case_id)) throw NotFound("director step not found");
	return *step;
}

Json Service::change(org::Tx& tx, const Json& step, StepChange change) const {
	const auto from = step.at("status").get<std::string>();
	if (!can_transition(from, change.status)) throw InvalidTransition("cannot transition " + from + " to " + change.status);
	change.id = step.at("id").get<std::string>();
	change.now = clock_.now_ms();
	auto updated = director::update_step(tx, change);
	if (!updated) throw NotFound("director step not found");
	return *updated;
}

void Service::notify(const Json& before, const Json& after) const {
	const bool status = before.at("status") != after.at("status");
	const bool note = after.at("status") == Json("blocked") && before.at("handoff_note") != after.at("handoff_note");
	if (changed_ && (status || note)) changed_(after.at("case_id").get<std::string>());
}

Json Service::update_step(const std::string& case_id, const std::string& step_id, const std::optional<std::string>& status, const std::optional<Json>& note) {
	const auto [before, after] = store_.write([&](org::Tx& tx) {
		const auto step = require_step(tx, case_id, step_id);
		StepChange next;
		next.status = status.value_or(step.at("status").get<std::string>());
		next.note = note;
		return std::pair{step, change(tx, step, next)};
	});
	notify(before, after);
	return after;
}

Json Service::request_decision(const std::string& case_id, const std::string& step_id, const Json& input) {
	const auto kind = input.at("kind").get<std::string>();
	const bool human = kind == "authority" || kind == "scope";	//権限とスコープは、前例が引けなければ人が決める
	Json record;
	const auto [before, after] = store_.write([&](org::Tx& tx) {
		const auto step = require_step(tx, case_id, step_id);
		record = Json{{"id", clock_.id("ddc_")}, {"case_id", case_id}, {"step_id", step_id}, {"kind", kind}, {"question", input.at("question")}, {"facts", input.at("facts")},
		{"options", input.at("options")}, {"impact", input.at("impact")}, {"decision", human ? "ask_human" : "self_judge"},
		{"instruction", human ? "Genius が利用できません。権限またはスコープの判断は人間の承認を待ってください。"
							  : "判断代行 (Genius) が不在または前例不足です。このセッションの通常判断で進めてください。"},
		{"genius_available", false}, {"genius_cards", Json::array()}, {"created_at", clock_.now_ms()}};
		insert_decision(tx, record);
		if (!human || closed(step) || step.at("status") == Json("blocked")) return std::pair{step, step};
		StepChange next;
		next.status = "blocked";
		return std::pair{step, change(tx, step, next)};
	});
	notify(before, after);
	return Json{{"decision", record}, {"step", after}};
}

std::optional<Json> Service::submit_plan(const std::string& case_id, const Json& input) {
	const auto markdown = input.at("markdown").get<std::string>();
	Json record;
	const auto done = store_.write([&](org::Tx& tx) -> std::optional<std::pair<Json, Json>> {
		const auto steps = list_steps(tx, case_id);
		const auto* step = plan_step(steps);
		if (!step) return std::nullopt;
		if (closed(*step)) throw InvalidTransition("plan step is closed");
		const auto acceptance = markdown_section(markdown, "受け入れ条件");
		if (!acceptance) throw InvalidTransition("acceptance criteria required");
		std::int64_t version = 1;
		for (const auto& decision : list_decisions(tx, case_id)) {
			if (decision.at("step_id") == step->at("id") && decision.at("plan_version").is_number()) version = std::max(version, decision.at("plan_version").get<std::int64_t>() + 1);
		}
		record = Json{{"id", clock_.id("ddc_")}, {"case_id", case_id}, {"step_id", step->at("id")}, {"kind", "design"}, {"question", "plan v" + std::to_string(version)}, {"facts", Json::array({markdown})},
			{"options", Json::array({"approve", "revise", "discard"})}, {"impact", *acceptance}, {"decision", "ask_human"}, {"instruction", "プランの承認・修正・破棄を選択してください。"},
			{"genius_available", false}, {"genius_cards", Json::array()}, {"created_at", clock_.now_ms()}, {"plan_version", version}, {"plan_md_ref", optional_text(input, "md_ref")}};
		insert_decision(tx, record);
		if (step->at("status") == Json("blocked")) return std::pair{*step, *step};
		StepChange next;
		next.status = "blocked";
		return std::pair{*step, change(tx, *step, next)};
	});
	if (!done) return std::nullopt;
	notify(done->first, done->second);
	return Json{{"decision", record}, {"step", done->second}};
}

std::optional<Json> Service::decide_plan(const std::string& case_id, const Json& input) {
	const auto done = store_.write([&](org::Tx& tx) -> std::optional<std::pair<Json, Json>> {
		const auto steps = list_steps(tx, case_id);
		const auto* step = plan_step(steps);
		if (!step) return std::nullopt;
		if (closed(*step)) throw InvalidTransition("plan step is closed");
		Json plan;
		for (const auto& decision : list_decisions(tx, case_id)) {
			if (decision.at("step_id") == step->at("id") && decision.at("plan_version").is_number()) plan = decision;
		}
		if (plan.is_null() || plan.at("plan_version") != input.at("version")) throw InvalidTransition("plan version superseded");
		if (!plan.at("human_answered_at").is_null()) throw InvalidTransition("plan already answered");
		const auto action = input.at("action").get<std::string>();
		const auto instruction = action == "revise" ? input.at("instruction").get<std::string>() : std::string();
		StepChange next;
		next.status = action == "discard" ? "cancelled" : action == "revise" ? "blocked" : "completed";
		next.note = action == "discard" ? "plan-discarded" : action == "revise" ? instruction : "plan-approved";
		next.plan_answer = std::pair{plan.at("id").get<std::string>(), action == "revise" ? "revise: " + instruction : action};
		return std::pair{*step, change(tx, *step, next)};
	});
	if (!done) return std::nullopt;
	notify(done->first, done->second);
	return done->second;
}

bool Service::settle(const std::string& step_id, const std::string& status, const std::optional<std::string>& note) {
	const auto updated = store_.write([&](org::Tx& tx) {
		StepChange next;
		next.id = step_id;
		next.status = status;
		if (note) next.note = *note;
		next.now = clock_.now_ms();
		next.expected = "active";
		return director::update_step(tx, next);
	});
	if (updated && changed_) changed_(updated->at("case_id").get<std::string>());
	return updated.has_value();
}

} // namespace concordia::director
