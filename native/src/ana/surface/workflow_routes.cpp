// Domain: ana-engine
#include "ana/surface/workflow_routes.hpp"

#include "ana/surface/views.hpp"

#include <set>

namespace concordia::ana::surface {

namespace {

constexpr const char* kRoot = "workflows";

constexpr const char* kEditor = "workflow-editor";
constexpr const char* kPublisher = "workflow-publisher";

bool may(const Runtime& runtime, const Person& person, std::string_view role, const std::string& project) {
	return person.verified && runtime.config().has_role(person.id, std::string(role), project);
}

int status_of(const std::string& code) {
	if (code == "not-found") return 404;
	if (code == "forbidden") return 403;
	if (code == "invalid") return 422;
	return 409;	//conflict・name-taken・unready・limit
}
std::unexpected<Refusal> refused(const workflows::Failure& failure) {
	return refuse(status_of(failure.code), failure.code == "invalid" ? "invalid_input" : failure.code == "not-found" ? "workflow_not_found" : failure.code, failure.message, failure.errors);
}

Json problems_json(const std::vector<ContractError>& errors) {
	Json out = Json::array();
	for (const auto& error : errors) out.push_back({{"path", error.path}, {"message", error.message}});
	return out;
}

//登録した仕事の段のうち、始めても起動しない物。登録は後から足せるので、保存と版の切り替えは止めない (起動は台帳が断る)
std::string job_notice(const Json& presets, const Json& with, const FlowDefinition& flow) {
	const auto listed = std::ranges::find_if(presets, [&with](const Json& preset) {
		return std::ranges::all_of(preset.at("with").items(), [&with](const auto& wanted) {
			const auto bound = with.find(wanted.key());
			return bound == with.end() || !bound->contains("const") || bound->at("const") == wanted.value();
		});
	});
	if (listed == presets.end()) return "登録に無い仕事。いまは始めても起動しない";
	const auto takes = [&](const char* name) { return std::ranges::contains(listed->at("inputs"), Json(name)); };
	for (const auto& [name, called] : {std::pair{"task", "頼みの文"}, {"item", "対象 (item)"}, {"previous", "前の答え"}}) {
		if (with.contains(name) && !takes(name)) return std::string("この登録は、") + called + "を受けない。いまは始めても起動しない";
	}
	if (takes("task") && !with.contains("task")) return "頼みの文がまだ無い。この登録は、文が無いと動かない";
	if (!with.contains("task") || !with.at("task").contains("text")) return {};
	const auto problem = task_problem(flow.raw.at("texts").at(with.at("task").at("text").get<std::string>()), std::ranges::contains(listed->at("textInputs"), Json("task")));
	return problem.empty() ? std::string() : "頼みの文を、いまの台帳は受けない (" + problem + ")。始めても起動しない";
}
//外のエージェントに頼む段のうち、始めても頼めない物
std::string task_notice(const AgentTaskRules* rules, const Json& with, const FlowDefinition& flow) {
	if (rules == nullptr) return {};
	if (with.contains("agent") && with.at("agent").contains("const")) {
		const auto agent = with.at("agent").at("const").get<std::string>();
		if (!rules->agents.contains(agent)) return agent + " に頼むことは、設定で開いていない。始めても頼めない";
	}
	if (!with.contains("task") || !with.at("task").contains("text")) return {};
	const auto problem = agent_task_problem(flow.raw.at("texts").at(with.at("task").at("text").get<std::string>()));
	return problem.empty() ? std::string() : "頼みの文を渡せない (" + problem + ")。始めても頼めない";
}
Json notices_json(const Runtime& runtime, const FlowDefinition& flow) {
	Json out = Json::array();
	std::optional<Json> presets;
	for (const auto& state : flow.raw.at("states")) {
		if (state.value("ask", "") == kTaskRequest) {
			if (auto notice = task_notice(runtime.task_rules(), state.value("with", Json::object()), flow); !notice.empty()) out.push_back({{"path", "flow." + state.at("id").get<std::string>()}, {"message", std::move(notice)}});
		}
		if (state.value("ask", "") != kJobStart) continue;
		if (!presets) presets = runtime.job_presets();
		if (auto notice = job_notice(*presets, state.value("with", Json::object()), flow); !notice.empty()) out.push_back({{"path", "flow." + state.at("id").get<std::string>()}, {"message", std::move(notice)}});
	}
	return out;
}

Json version_json(const workflows::VersionRecord& version, bool with_flow) {
	Json out = {{"rev", version.rev}, {"group", version.group}, {"title", version.title}, {"digest", version.digest}, {"by", version.by}, {"at", format_time(version.at)}};
	if (with_flow) out["flow"] = version.flow;
	return out;
}

Json entry_json(Runtime& runtime, const Person& person, const workflows::Entry& entry) {
	Json out = {{"uid", entry.uid}, {"project", entry.project}, {"group", entry.group}, {"title", entry.title}, {"latest", entry.latest}, {"active", entry.active},
		{"updatedAt", format_time(entry.updated_at)}, {"canEdit", may(runtime, person, kEditor, entry.project)},
		{"canPublish", may(runtime, person, kPublisher, entry.project)}, {"canStart", may(runtime, person, kOperatorRole, entry.project)}};
	if (entry.next_at != 0) out["nextAt"] = format_time(entry.next_at);
	if (!entry.scheduled_run.empty()) out["scheduledRun"] = entry.scheduled_run;
	if (!entry.schedule_note.empty()) out["scheduleNote"] = entry.schedule_note;
	const auto kept = runtime.workflows()->version(entry.uid, entry.active == 0 ? entry.latest : entry.active);
	const auto flow = kept ? parse_flow(kept->flow) : std::unexpected(ContractError{"flow", "動かす版の記録が無い"});
	out["steps"] = flow ? outline_json(*flow) : Json::array();
	if (entry.active == 0) return out;
	out["activeDigest"] = entry.active_digest;
	//動かしてよいことにした後で、相手の宣言や許可が変わっていないか
	const auto errors = flow ? runtime.engine().check(entry.project, *flow) : std::vector{flow.error()};
	out["startable"] = errors.empty();
	out["problems"] = problems_json(errors);
	out["notices"] = flow ? notices_json(runtime, *flow) : Json::array();
	return out;
}

std::set<std::string> roles_in(const Config& config, const std::string& project) {
	std::set<std::string> out;
	for (const auto& grant : config.roles) {
		if (grant.projects.contains(project) || grant.projects.contains("*")) out.insert(grant.roles.begin(), grant.roles.end());
	}
	//作る側の役割は、判断に答える役割の候補ではない
	out.erase(kEditor);
	out.erase(kPublisher);
	return out;
}

Json list(Runtime& runtime, const Person& person) {
	Json entries = Json::array();
	for (const auto& entry : runtime.workflows()->entries()) entries.push_back(entry_json(runtime, person, entry));
	Json projects = Json::array();
	for (const auto& project : runtime.config().workflow_projects) projects.push_back({{"project", project}, {"edit", may(runtime, person, kEditor, project)}, {"publish", may(runtime, person, kPublisher, project)}, {"operate", may(runtime, person, kOperatorRole, project)}});
	return {{"workflows", std::move(entries)}, {"projects", std::move(projects)}, {"schedules", runtime.config().workflow_schedules}, {"viewer", {{"verified", person.verified}}}};
}

//段に使える機能。使えない物も、理由を付けて見せる
Outcome parts(const Runtime& runtime, const std::optional<std::string>& project) {
	if (!project || !runtime.config().workflow_projects.contains(*project)) return refuse(422, "invalid_input", "登録を開いているプロジェクトを project に書く");
	Json actions = Json::array();
	for (const auto& status : runtime.services()) {
		if (!status.view.catalog) continue;
		for (const auto& raw : status.view.catalog->raw.at("answers")) {
			const Action& action = *status.view.catalog->action(raw.at("subject").get_ref<const std::string&>());
			std::string why = status.note;
			if (const auto pin = runtime.resolve(*project, action.subject); !pin) why = pin.error();
			else if (action.exec.write && !status.writes_open) why = "このサービスへの書込はまだ有効にしていない";
			else if (action.auth.person) why = "本人の操作が要る機能は、委譲の口ができるまで動かない";
			else if (action.lifecycle.state != LifeState::active) why = "廃止予定か廃止";
			Json part = {{"subject", action.subject}, {"version", action.version.text()}, {"service", status.view.service}, {"summary", action.summary}, {"needs", raw.at("needs")}, {"outcomes", raw.at("outcomes")}, {"errors", Json::array()},
				{"writes", action.exec.write}, {"confirm", action.exec.write && !status.registered}, {"usable", why.empty()}};
			for (const auto& error : action.errors) part["errors"].push_back(error.name);
			if (!why.empty()) part["why"] = std::move(why);
			if (action.auth.role) part["role"] = *action.auth.role;
			actions.push_back(std::move(part));
		}
	}
	return Json{{"project", *project}, {"actions", std::move(actions)}, {"roles", roles_in(runtime.config(), *project)}, {"presets", {{std::string(kJobStart), runtime.job_presets()}}}};
}

Outcome one(Runtime& runtime, const Person& person, const std::string& uid) {
	const auto entry = runtime.workflows()->find(uid);
	if (!entry) return refuse(404, "workflow_not_found", "ワークフローが無い");
	Json versions = Json::array();
	for (const auto& version : runtime.workflows()->versions(uid)) versions.push_back(version_json(version, true));
	return Json{{"workflow", entry_json(runtime, person, *entry)}, {"versions", std::move(versions)}};
}

Allowed<workflows::Draft> read_draft(const Runtime& runtime, const Person& person, const Json& body) {
	ObjectReader r(body, "body", {"project", "uid", "baseRev", "group", "title", "definition"});
	workflows::Draft draft;
	draft.project = r.id("project");
	draft.uid = r.optional_name("uid").value_or("");
	draft.base_rev = r.optional_integer("baseRev", 1, kMaxSafeInteger - 1).value_or(0);
	draft.group = r.text("group");
	draft.title = r.text("title");
	if (const Json* definition = r.member("definition")) draft.body = *definition;
	if (r.ok() && draft.uid.empty() != (draft.base_rev == 0)) r.fail("baseRev", "uid と baseRev は一緒に書く");
	if (!r.ok()) return invalid(*r.error());
	if (!runtime.config().workflow_projects.contains(draft.project)) return refuse(403, "forbidden", "このプロジェクトには、画面からの登録を開いていない");
	if (!may(runtime, person, kEditor, draft.project)) return refuse(403, "forbidden", "このプロジェクトのワークフローを編集する役割 (workflow-editor) が無い");
	return draft;
}

Outcome check(Runtime& runtime, const Person& person, const Json& body) {
	const auto draft = read_draft(runtime, person, body);
	if (!draft) return std::unexpected(draft.error());
	const auto flow = workflows::Book::compile(*draft, draft->uid.empty() ? "wf-new" : draft->uid, draft->base_rev + 1);
	const auto errors = flow ? runtime.engine().check(draft->project, *flow) : flow.error().errors;
	if (!flow && errors.empty()) return refused(flow.error());
	return Json{{"startable", errors.empty()}, {"problems", problems_json(errors)}, {"notices", flow ? notices_json(runtime, *flow) : Json::array()}};
}

Outcome save(Runtime& runtime, const Person& person, const Json& body) {
	const auto draft = read_draft(runtime, person, body);
	if (!draft) return std::unexpected(draft.error());
	const auto saved = runtime.workflows()->save(*draft, person.id);
	if (!saved) return refused(saved.error());
	return Json{{"workflow", entry_json(runtime, person, *runtime.workflows()->find(saved->uid))}, {"version", version_json(*saved, true)}};
}

Outcome change(Runtime& runtime, const Person& person, const std::string& uid, bool activates, const Json& body) {
	const ObjectReader closed(body, "body", {});
	ObjectReader r(body, "body", {"rev", "digest"});
	const auto rev = activates ? r.integer("rev", 1, kMaxSafeInteger) : 0;
	const auto digest = activates ? r.hash("digest") : std::string();
	if (const auto& problem = activates ? r.error() : closed.error()) return invalid(*problem);
	auto& book = *runtime.workflows();
	const auto entry = book.find(uid);
	if (!entry) return refuse(404, "workflow_not_found", "ワークフローが無い");
	if (!may(runtime, person, kPublisher, entry->project)) return refuse(403, "forbidden", "動かす版を決める役割 (workflow-publisher) が無い");
	//登録を閉じたプロジェクトでも、止めることはできる
	if (activates && !runtime.config().workflow_projects.contains(entry->project)) return refuse(403, "forbidden", "このプロジェクトには、画面からの登録を開いていない");
	const auto changed = activates ? book.activate(uid, rev, digest, person.id) : book.stop(uid, person.id);
	if (!changed) return refused(changed.error());
	return Json{{"workflow", entry_json(runtime, person, *changed)}};
}

Json gate_row(const workflows::GateAttempt& a) {
	Json row = a.fixed;
	row.update({{"id", a.id}, {"number", a.number}, {"project", a.project}, {"candidate", a.candidate}, {"pin", a.pin}, {"sequence", a.sequence}, {"lastEvent", a.event},
		{"changed", a.changed}, {"replaced", a.replaced}, {"testStatus", a.status}, {"verdicts", a.verdicts}, {"checks", a.policy.at("checks")},
		{"receiptStep", a.policy.at("destination").at("receiptStep")}, {"acceptedAt", format_time(a.at)}, {"formalAcceptance", false}, {"merge", false}});
	if (!a.run.empty()) row["run"] = a.run;
	if (a.judged_at != 0) row.update({{"report", a.report}, {"judgedAt", format_time(a.judged_at)}});
	return row;
}

//候補ごとの今の回。始めたり答えたりはしない
Json gates(Runtime& runtime, const Person& person) {
	Json out = Json::array();
	for (const auto& a : runtime.gates()->latest()) {
		if (!may(runtime, person, kOperatorRole, a.project)) continue;
		out.push_back(gate_row(a));
	}
	return {{"gates", std::move(out)}, {"viewer", {{"verified", person.verified}}}};
}

//必須の検査の通知を受ける口。出所を確かめた通知だけを、本人の operator が渡す。
//受けただけでは始めない。始めるのは別の口で、どちらも人のいない起動にはならない
Outcome gate_notify(Runtime& runtime, const Person& person, const Json& body) {
	ObjectReader r(body, "body", {"project", "event"});
	const auto project = r.id("project");
	const Json* event = r.member("event");
	if (!r.ok() || event == nullptr || !event->is_object()) return invalid(r.ok() ? ContractError{"body.event", "通知の本文が要る"} : *r.error());
	if (!may(runtime, person, kOperatorRole, project)) return refuse(403, "forbidden", "このプロジェクトの必須の検査を受ける役割 (operator) が無い");
	const auto accepted = runtime.gates()->accept(project, *event, person);
	if (!accepted) return refused(accepted.error());
	return Json{{"gate", gate_row(*accepted)}};
}

Outcome gate_start(Runtime& runtime, const Person& person, const std::string& attempt, const Json& body) {
	ObjectReader r(body, "body", {"facts"});
	const Json* facts = r.member("facts");
	if (!r.ok() || facts == nullptr || !facts->is_object()) return invalid(r.ok() ? ContractError{"body.facts", "通知の外で確かめた値が要る"} : *r.error());
	const auto started = runtime.gates()->start(attempt, *facts, person);
	if (!started) return refused(started.error());
	return Json{{"gate", gate_row(*started)}};
}

} // namespace

std::optional<Outcome> read_workflows(Runtime& runtime, const Person& person, const std::vector<std::string_view>& path, const std::optional<std::string>& project) {
	if (runtime.workflows() == nullptr || path.empty() || path[0] != kRoot || path.size() > 2) return std::nullopt;
	if (path.size() == 1) return list(runtime, person);
	if (path[1] == "gates") return gates(runtime, person);
	return path[1] == "parts" ? parts(runtime, project) : one(runtime, person, std::string(path[1]));
}

std::function<Outcome(Runtime&, const Person&, const Json&)> workflow_operation(const Runtime& runtime, const std::vector<std::string_view>& path) {
	if (runtime.workflows() == nullptr || path.empty() || path[0] != kRoot) return {};
	if (path.size() == 1) return save;
	if (path.size() == 2 && path[1] == "check") return check;
	if (path.size() == 2 && path[1] == "gates") return gate_notify;
	if (path.size() == 4 && path[1] == "gates" && path[3] == "start") {
		return [attempt = std::string(path[2])](Runtime& runtime, const Person& person, const Json& body) { return gate_start(runtime, person, attempt, body); };
	}
	if (path.size() != 3 || (path[2] != "activate" && path[2] != "stop")) return {};
	return [uid = std::string(path[1]), activates = path[2] == "activate"](Runtime& runtime, const Person& person, const Json& body) { return change(runtime, person, uid, activates, body); };
}

std::optional<Refusal> workflow_start_problem(Runtime& runtime, const StartRequest& request) {
	if (runtime.workflows() == nullptr) return std::nullopt;
	const auto entry = runtime.workflows()->find(request.flow);
	if (!entry) return std::nullopt;
	if (entry->project != request.project) return Refusal{403, "forbidden", "このワークフローは別のプロジェクトのもの", {}};
	if (!request.flow_digest) return Refusal{422, "invalid_input", "画面で作ったワークフローは、確かめた版のダイジェスト (flowDigest) が要る", {}};
	return std::nullopt;
}

} // namespace concordia::ana::surface
