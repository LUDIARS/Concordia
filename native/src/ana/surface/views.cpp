// Domain: ana-engine
// @spec ANA-Cc (運営エンジン) の実装の決めごと / 5. 組み込みと設定 / 5.4 カード・画面・計測
#include "ana/surface/views.hpp"

#include "ana/evidence/completion.hpp"
#include "ana/surface/explain.hpp"
#include "ana/surface/metrics.hpp"

#include <algorithm>

namespace concordia::ana::surface {

namespace {

constexpr std::int64_t kHistoryPage = 1000;
//1 つの run で返す履歴の上限。超えたら古い方を落とし、落としたことを知らせる
constexpr std::size_t kMaxHistory = 2000;
//判断の期限は最長 90 日 (contract/flow)。それより前に開いた判断は、もう答えられていない
constexpr std::int64_t kLongestWaitMs = 90 * kMaxDurationMs;
constexpr std::int64_t kHourMs = 3600000;

void put(Json& out, const char* key, const std::string& value) {
	if (!value.empty()) out[key] = value;
}
void put_time(Json& out, const char* key, const std::optional<std::int64_t>& value) {
	if (value) out[key] = format_time(*value);
}

//固定した定義を 1 度だけ読む
class Flows {
public:
	explicit Flows(LedgerTx& tx) : tx_(tx) {}
	const FlowDefinition& of(const Run& run) {
		const auto known = read_.find(run.flow_digest);
		if (known != read_.end()) return known->second;
		const auto raw = ledger::flow_json(tx_, run.flow_digest);
		auto flow = raw ? parse_flow(*raw) : std::unexpected(ContractError{"flow", "固定した定義が無い"});
		if (!flow) throw std::runtime_error("ana surface: " + flow.error().text());
		return read_.emplace(run.flow_digest, std::move(*flow)).first->second;
	}

private:
	LedgerTx& tx_;
	std::map<std::string, FlowDefinition> read_;
};

Json summary_of(LedgerTx& tx, Flows& flows, const Run& run, std::int64_t now) {
	const auto work = ledger::work(tx, run.work);
	const auto& flow = flows.of(run);
	const auto* state = flow.state(run.state);
	const bool late = state != nullptr && stalled(run, *state, now);
	Json out = {{"id", run.id}, {"work", run.work}, {"title", work ? work->title : ""}, {"project", run.project}, {"flow", run.flow}, {"flowSummary", flow.summary},
		{"status", std::string(name_of(run.status))}, {"statusText", std::string(status_text(run.status))}, {"state", run.state},
		{"stateText", state != nullptr ? place_text(run, *state) : ""}, {"stalled", late}, {"unsure", run.step.lost_at.has_value()}, {"needsPerson", needs_attention(run, late)},
		{"createdAt", format_time(run.created_at)}, {"updatedAt", format_time(run.updated_at)}};
	put_time(out, "finishedAt", run.finished_at);
	//ループの画面 (spec/feature/workflow-loops.md) が、何周めかと、いつからこの段かを出すのに使う
	const auto visits = run.visits.find(run.state);
	out["visits"] = visits == run.visits.end() ? 0 : visits->second;
	if (!is_terminal(run.status)) {
		out["enteredAt"] = format_time(run.step.entered_at);
		const auto reason = reason_of(run);
		put(out, "why", reason.why);
		put(out, "next", reason.next);
	}
	put(out, "reason", run.reason);
	put(out, "message", run.message);
	return out;
}

//頼む内容の 1 項目ずつ。値は文字列にして、画面がそのまま文字として出せるようにする
Json request_rows(const Json& args) {
	Json out = Json::array();
	for (const auto& [name, value] : args.items()) {
		if (value.is_object()) {
			for (const auto& [part, inner] : value.items()) out.push_back({{"name", name + "." + part}, {"value", inner.is_string() ? inner.get<std::string>() : inner.dump()}});
		} else {
			out.push_back({{"name", name}, {"value", value.is_string() ? value.get<std::string>() : value.dump()}});
		}
	}
	return out;
}

Json decision_json(Runtime& runtime, LedgerTx& tx, Flows& flows, const Decision& decision, const Run& run) {
	const auto work = ledger::work(tx, decision.work);
	Json out = {{"id", decision.id}, {"rev", decision.rev}, {"run", decision.run}, {"project", decision.project}, {"title", work ? work->title : ""},
		{"command", decision.command}, {"reason", decision.reason}, {"role", decision.role}, {"status", std::string(name_of(decision.status))}, {"attempt", decision.attempt},
		{"createdAt", format_time(decision.created_at)}, {"expiresAt", format_time(decision.expires_at)}};
	if (work) out["target"] = target_text(*work, decision);
	if (decision.choice) out["choice"] = std::string(name_of(*decision.choice));
	put(out, "settledBy", decision.settled_by);
	put_time(out, "settledAt", decision.settled_at);
	put(out, "taskRevision", decision.task_revision);
	put(out, "inputHash", decision.input_hash);
	put(out, "idem", decision.idem);
	if (decision.pin) out["pin"] = to_json(*decision.pin);
	if (decision.status != DecisionStatus::open) return out;
	const auto* state = flows.of(run).state(run.state);
	if (state == nullptr) return out;
	const auto action = decision.pin ? runtime.action(*decision.pin) : nullptr;
	const auto then = consequences(flows.of(run), *state, action.get());
	out["then"] = {{"allow", then.allow}, {"deny", then.deny}, {"expire", then.expire}, {"writes", then.writes}};
	//サービスに頼まない工程では、始めたときの入力が判断の対象になる
	Json asked = state->ask ? run.step.args : run.inputs;
	if (state->ask) {
		//頼む文は、ハッシュではなく文を見せる
		for (const auto& [name, binding] : state->with) {
			if (binding.source == Binding::Source::written) asked[name] = flows.of(run).texts.at(binding.name);
		}
	}
	out["request"] = request_rows(asked);
	return out;
}

//答えを読んでから決められるように、直前の仕事の答えの場所を、判断の内容に添える。台帳を引くので、読み取りの取引の外で呼ぶ
void add_answers(Runtime& runtime, Json& decisions) {
	for (auto& decision : decisions) {
		if (!decision.contains("request")) continue;
		const auto job = runtime.last_job(decision.at("project"), decision.at("run"));
		if (job && !job->answer.empty()) decision["request"].push_back({{"name", "answer"}, {"value", job->answer}, {"answerOf", *job->request_id}, {"kept", job->kept}});
		const auto reply = runtime.last_reply(decision.at("project"), decision.at("run"));
		if (reply) decision["request"].push_back({{"name", "reply"}, {"value", reply->text}, {"replyOf", reply->execution}, {"readable", reply->replied}});
	}
}

std::string_view kick_text(const Kick& kick) {
	if (kick.disposition == KickDisposition::withdrawn_before_send) return "送る前に取り下げた";
	if (kick.disposition == KickDisposition::not_accepted) return "受け付けられていない";
	if (!kick.refused.empty()) return "断られた";
	if (kick.result) {
		switch (kick.result->status) {
		case ExecStatus::succeeded: return "成功";
		case ExecStatus::failed: return "失敗";
		case ExecStatus::cancelled: return "取消";
		case ExecStatus::timed_out: return "期限切れ";
		default: break;
		}
	}
	switch (kick.observation) {
	case KickObservation::prepared: return "送る前";
	case KickObservation::sent: return "送った";
	case KickObservation::accepted: return "受け付けられた";
	case KickObservation::running: return "実行中";
	default: return "不明";
	}
}

std::string_view effect_text(Effect value) {
	switch (value) {
	case Effect::none: return "何も変えていない";
	case Effect::committed: return "反映された";
	case Effect::partial: return "一部だけ反映された";
	case Effect::unknown: break;
	}
	return "反映されたか分からない";
}

Json kick_json(const Runtime& runtime, const FlowDefinition& flow, const Kick& kick) {
	const auto* state = flow.state(kick.state);
	const auto action = runtime.action(kick.pin);
	Json out = {{"id", kick.id}, {"state", kick.state}, {"stateText", state != nullptr ? state->summary : ""}, {"service", kick.pin.service}, {"subject", kick.pin.subject},
		{"actionText", action ? action->summary : ""}, {"attempt", kick.attempt}, {"observation", std::string(name_of(kick.observation))},
		{"disposition", std::string(name_of(kick.disposition))}, {"text", std::string(kick_text(kick))}, {"idem", kick.idem}, {"createdAt", format_time(kick.created_at)}};
	put(out, "previous", kick.previous);
	put(out, "parent", kick.parent);
	put(out, "approval", kick.approval);
	put(out, "refused", kick.refused);
	put(out, "execution", kick.execution);
	put_time(out, "sentAt", kick.sent_at);
	if (kick.result) {
		out["effect"] = std::string(name_of(kick.result->effect));
		out["effectText"] = std::string(effect_text(kick.result->effect));
		out["finishedAt"] = format_time(kick.result->finished_at);
		if (kick.result->outcome) out["outcome"] = *kick.result->outcome;
		if (kick.result->error) out["error"] = kick.result->error->kind;
	}
	return out;
}

Json cancel_json(const CancelIntent& cancel) {
	Json out = {{"id", cancel.id}, {"reason", cancel.reason}, {"by", cancel.by}, {"requestedAt", format_time(cancel.requested_at)}, {"accepted", cancel.accepted},
		{"givenUp", cancel.given_up}};
	out["text"] = cancel.given_up ? "途中では止められないので、終わりを待っている" : cancel.accepted ? "サービスが取消を受け付けた。止まったことを確かめている" : "取消を頼んでいる";
	put(out, "note", cancel.note);
	return out;
}

Json evidence_json(const PublicationBundle& bundle) {
	const auto judged = judge_publication(bundle);
	Json gaps = Json::array();
	for (const auto& gap : judged.gaps) {
		gaps.push_back({{"code", gap.code}, {"kind", std::string(name_of(gap.kind))}, {"next", std::string(name_of(gap.next))}, {"message", gap.message}});
	}
	return {{"complete", judged.complete}, {"gaps", std::move(gaps)}, {"record", to_json(bundle)}};
}

Json steps_json(const FlowDefinition& flow, const Run& run) {
	Json out = Json::array();
	for (const auto& state : flow.states) {
		const auto visits = run.visits.find(state.id);
		const bool here = state.id == run.state;
		const std::int64_t times = visits == run.visits.end() ? 0 : visits->second;
		if (state.end && !here) continue;	//通っていない終わり方は並べない
		out.push_back({{"id", state.id}, {"text", here ? place_text(run, state) : state.summary}, {"current", here}, {"end", state.end && is_terminal(run.status)}, {"visits", times}});
	}
	return out;
}

//ある時刻より前の最後の seq。履歴は追記だけなので、時刻は seq の順に並んでいる
std::int64_t seq_before(LedgerTx& tx, std::int64_t at) {
	const auto starts_late = [&tx, at](std::int64_t after) {
		const auto next = tx.history({}, after, 1);
		return next.empty() || next.front().at >= at;
	};
	std::int64_t low = 0;
	if (starts_late(low)) return low;
	std::int64_t high = 1;
	while (!starts_late(high)) high *= 2;
	while (high - low > 1) {
		const auto middle = low + (high - low) / 2;
		(starts_late(middle) ? high : low) = middle;
	}
	return high;
}

} // namespace

Json runs_view(Runtime& runtime, std::int64_t limit) {
	Json runs = Json::array();
	runtime.read([&](LedgerTx& tx) {
		runs = Json::array();
		Flows flows(tx);
		//進行中のものは、件数の上限で落とさない
		auto shown = ledger::open_runs(tx);
		std::ranges::sort(shown, std::ranges::greater{}, &Run::updated_at);
		for (auto& run : ledger::recent_runs(tx, limit)) {
			if (is_terminal(run.status)) shown.push_back(std::move(run));
		}
		for (const auto& run : shown) runs.push_back(summary_of(tx, flows, run, runtime.now()));
	});
	return {{"runs", std::move(runs)}};
}

std::string replay_problem(LedgerTx& tx, const Run& run) {
	const auto work = ledger::work(tx, run.work);
	if (!work || work->basis || work->publication) return "タスクか公開に結び付いた実行は、そのタスクから始め直す";
	return run.started_by == "event" ? "知らせで始まった実行は、同じ知らせからしか始まらない" : "";
}

std::optional<Json> run_view(Runtime& runtime, const std::string& id) {
	std::optional<Json> out;
	std::vector<std::pair<std::size_t, std::string>> agents;	//kicks の何番目か → 走行の実行
	runtime.read([&](LedgerTx& tx) {
		out.reset();
		agents.clear();
		const auto run = ledger::run(tx, id);
		if (!run) return;
		Flows flows(tx);
		const auto& flow = flows.of(*run);
		out = Json{{"run", summary_of(tx, flows, *run, runtime.now())}, {"steps", steps_json(flow, *run)}};
		auto& head = (*out)["run"];
		put(head, "parent", run->parent);
		put(head, "requester", run->requester);
		if (run->replay_of) head["replayOf"] = *run->replay_of;
		head["startedBy"] = run->started_by;
		head["flowRev"] = run->flow_rev;
		head["met"] = run->met;
		(*out)["outputs"] = request_rows(Engine::outputs_of(*run, flow));
		//同じ版と同じ入力でもう一度動かせるか。仕事や公開に結び付いた物は、結び付け直しが要るので出さない
		(*out)["canReplay"] = is_terminal(run->status) && replay_problem(tx, *run).empty();
		if (run->cancel) (*out)["cancel"] = cancel_json(*run->cancel);
		if (const auto work = ledger::work(tx, run->work); work && work->publication) (*out)["publication"] = evidence_json(ledger::evidence(tx, *work));

		auto kicks = Json::array();
		for (const auto& kick : ledger::kicks_of_run(tx, id)) {
			if ((kick.pin.service == kAgentService || kick.pin.service == kJobService || kick.pin.service == kTaskService) && !kick.execution.empty()) agents.emplace_back(kicks.size(), kick.execution);
			kicks.push_back(kick_json(runtime, flow, kick));
		}
		(*out)["kicks"] = std::move(kicks);

		std::vector<HistoryEntry> entries;
		for (std::int64_t after = 0;;) {
			auto page = tx.history(id, after, kHistoryPage);
			if (page.empty()) break;
			after = page.back().seq;
			std::ranges::move(page, std::back_inserter(entries));
		}
		const bool cut = entries.size() > kMaxHistory;
		if (cut) entries.erase(entries.begin(), entries.end() - static_cast<std::ptrdiff_t>(kMaxHistory));
		auto history = Json::array();
		auto trace = Json::array();
		auto decisions = Json::array();
		for (const auto& entry : entries) {
			if (entry.kind == "call") {
				auto row = entry.body;
				row["at"] = format_time(entry.at);
				trace.push_back(std::move(row));
				continue;
			}
			history.push_back({{"at", format_time(entry.at)}, {"kind", entry.kind}, {"text", history_text(entry)}, {"detail", entry.body}});
			if (entry.kind != "decision.opened") continue;
			const auto key = entry.body.at("decision").get<std::string>() + "." + std::to_string(entry.body.at("rev").get<std::int64_t>());
			if (const auto decision = ledger::decision(tx, key)) decisions.push_back(decision_json(runtime, tx, flows, *decision, *run));
		}
		(*out)["decisions"] = std::move(decisions);
		(*out)["history"] = std::move(history);
		(*out)["historyCut"] = cut;
		(*out)["trace"] = std::move(trace);
	});
	if (out) add_answers(runtime, (*out)["decisions"]);
	for (const auto& [index, execution] : agents) {
		if (const auto job = runtime.job_run(execution)) {
			auto& kick = (*out)["kicks"][index];
			kick[job->unknown ? "agentUnknown" : "agentSummary"] = job->text;
			if (job->request_id) kick["request"] = *job->request_id;
			if (!job->answer.empty()) kick["answerPlace"] = job->answer;
			if (!job->kept.is_null()) kick["kept"] = job->kept;
			continue;
		}
		if (const auto task = runtime.agent_task(execution)) {
			auto& kick = (*out)["kicks"][index];
			kick["agentSummary"] = task->text;
			if (task->replied) kick["replyOf"] = task->execution;
			continue;
		}
		const auto view = runtime.agent_run(execution);
		if (!view) continue;
		auto& kick = (*out)["kicks"][index];
		if (view->summary) kick["agentSummary"] = *view->summary;
		if (view->result_url) kick["agentUrl"] = *view->result_url;
		if (view->unknown_reason) kick["agentUnknown"] = *view->unknown_reason;
	}
	return out;
}

Json decisions_view(Runtime& runtime, const Person& person) {
	Json decisions = Json::array();
	runtime.read([&](LedgerTx& tx) {
		decisions = Json::array();
		Flows flows(tx);
		for (const auto& decision : ledger::open_decisions(tx)) {
			const auto run = ledger::run(tx, decision.run);
			//一時停止中や取消中の run の判断は、答えても受けられないので出さない
			if (!run || run->status != RunStatus::waiting_person || run->step.decision != decision.key()) continue;
			auto row = decision_json(runtime, tx, flows, decision, *run);
			row["canAnswer"] = person.verified && runtime.config().has_role(person.id, decision.role, decision.project);
			decisions.push_back(std::move(row));
		}
	});
	add_answers(runtime, decisions);
	return {{"decisions", std::move(decisions)}};
}

Json reply_json(const AgentTaskReply& reply) {
	Json out = {{"run", reply.run}, {"agent", reply.agent}, {"title", reply.title}, {"done", reply.done}, {"at", reply.at}, {"text", reply.text}};
	if (reply.url) out["url"] = *reply.url;
	return out;
}

Json outline_json(const FlowDefinition& flow) {
	Json out = Json::array();
	for (const auto& state : flow.states) {
		if (state.end) continue;
		Json row = {{"id", state.id}, {"text", state.summary}};
		if (state.ask) {
			row["asks"] = *state.ask;
			const auto agent = state.with.find("agent");
			if (*state.ask == kTaskRequest && agent != state.with.end() && agent->second.source == Binding::Source::constant) row["agent"] = agent->second.name;
		}
		if (state.decision) row["role"] = state.decision->role;
		out.push_back(std::move(row));
	}
	return out;
}

Json services_view(const Runtime& runtime) {
	Json out = Json::array();
	for (const auto& status : runtime.services()) {
		Json row = {{"service", status.view.service}, {"ready", status.view.catalog != nullptr && status.view.problem.empty()}, {"allowedSubjects", status.view.subjects},
			{"allowedProjects", status.projects}, {"approvedWrites", status.writes_open}};
		put(row, "problem", status.view.problem);
		put(row, "note", status.note);
		if (status.view.catalog) {
			const auto& catalog = *status.view.catalog;
			row["summary"] = catalog.summary;
			row["revision"] = catalog.revision;
			row["declRev"] = catalog.decl_rev;
			Json actions = Json::array();
			for (const auto& action : catalog.answers) {
				actions.push_back({{"subject", action.subject}, {"version", action.version.text()}, {"summary", action.summary}, {"writes", action.exec.write},
					{"allowed", status.view.subjects.contains(action.subject)}, {"needsPerson", action.auth.person}, {"needsApproval", action.auth.human_approval}});
			}
			row["actions"] = std::move(actions);
		}
		out.push_back(std::move(row));
	}
	return {{"services", std::move(out)}};
}

Json flows_view(Runtime& runtime, const std::optional<std::string>& project) {
	std::set<std::string> projects;
	if (project) {
		projects.insert(*project);
	} else {
		for (const auto& grant : runtime.config().roles) projects.insert(grant.projects.begin(), grant.projects.end());
		for (const auto& target : runtime.config().targets) projects.insert(target.project);
		projects.erase("*");
	}
	Json out = Json::array();
	for (const auto& flow : runtime.engine().flows()) {
		Json checks = Json::array();
		for (const auto& name : projects) {
			Json problems = Json::array();
			for (const auto& error : runtime.engine().check(name, flow)) problems.push_back(error.text());
			checks.push_back({{"project", name}, {"startable", problems.empty()}, {"problems", std::move(problems)}});
		}
		out.push_back({{"flow", flow.flow}, {"rev", flow.rev}, {"summary", flow.summary}, {"digest", flow.digest}, {"byPerson", flow.by_person},
			{"bySchedule", flow.by_schedule}, {"needsEntity", flow.once_per_entity}, {"needsPublication", flow.publication.has_value()}, {"steps", outline_json(flow)}, {"projects", std::move(checks)}});
	}
	return {{"flows", std::move(out)}};
}

Json metrics_view(Runtime& runtime, std::int64_t since_hours) {
	const auto until = runtime.now() + 1;
	const auto since = until - since_hours * kHourMs;
	Metrics metrics(since, until);
	std::int64_t after = 0;
	runtime.read([&](LedgerTx& tx) { after = seq_before(tx, since - kLongestWaitMs); });
	//長い履歴でも台帳を続けて占めないように、区切って読む
	for (bool more = true; more;) {
		runtime.read([&](LedgerTx& tx) {
			const auto page = tx.history({}, after, kHistoryPage);
			for (const auto& entry : page) metrics.add(entry);
			more = !page.empty();
			if (more) after = page.back().seq;
		});
	}
	auto out = metrics.result();
	out["sinceHours"] = since_hours;
	return out;
}

Json run_summary(Runtime& runtime, const Run& run) {
	Json out;
	runtime.read([&](LedgerTx& tx) {
		Flows flows(tx);
		out = summary_of(tx, flows, run, runtime.now());
	});
	return out;
}

} // namespace concordia::ana::surface
