// Domain: auto-loop
#include "auto_loop/loop.hpp"

#include "shared/redact.hpp"
#include "shared/text.hpp"
#include "taskflow/policy.hpp"

#include <algorithm>

namespace concordia::auto_loop {

namespace {

constexpr const char* kLostReason =
	"渡した作業の結果が、Cc の再起動などで分からなくなりました。済んでいないか (Revisor の審査や枝) を確かめて、もう一度渡してよいかを決めてください。";
constexpr const char* kClosedInActio = "Actio で閉じられました。";
constexpr const char* kGone = "作業が Actio に見つかりません (消された・プロジェクトのつながりが外れた)。";
constexpr const char* kChanged = "人の返事の後に、作業の中身が変わりました。今の中身で進めてよいかを決めてください。";

//渡したことのある作業は、中身が変わっても自動では渡し直さない
bool was_handed_over(const Ask& ask) { return ask.basis == name_of(Basis::Runner) || ask.basis == name_of(Basis::Lost); }

std::string human_action(const Ask& ask) {
	return "範囲: " + scope_label(ask.scope) + "。" + ask.reason + "\n管制の画面で「承認」「断る」か、条件付きの承認で答える。承認は、今の中身のこの作業を 1 度渡すことだけに効く。";
}

} // namespace

std::optional<TaskDetail> Loop::find(const std::string& project, const std::string& reference) const {
	try {
		return ports_.read(project, reference);
	} catch (const MissingTask&) {
		return std::nullopt;
	}
}

bool is_available(const Candidate& task) { return task.status == "pending" && !task.assigned && !taskflow::is_human_confirmation(task.title); }

bool Loop::guarded(const std::string& what, const std::function<void()>& step) const {
	try {
		step();
		return true;
	} catch (const std::exception& error) {
		if (ports_.log) ports_.log("auto-loop: " + what + " failed: " + error.what());
		return false;
	}
}

void Loop::tick(const std::function<bool()>& owns) {
	if (!owns()) return;
	settle(owns);
	if (!owns()) return;
	sync_cards(owns);
	open_queued(owns);
	if (!owns()) return;
	select(owns);
	//点検で足した分を、次の回まで待たせない
	if (owns()) open_queued(owns);
}

// ---- 渡した作業 ----

void Loop::settle(const std::function<bool()>& owns) {
	stranded_ = 0;
	const auto rows = store_.tasks({"reserved", "delegated", "pr_submitted", "stopping"});
	std::erase_if(lost_since_, [&](const auto& entry) { return std::none_of(rows.begin(), rows.end(), [&](const auto& row) { return row.reference == entry.first; }); });
	std::erase_if(paused_until_, [&](const auto& entry) { return entry.second <= now(); });
	for (const auto& row : rows) {
		if (!owns()) return;
		(void)guarded("reading the result of " + row.reference, [&] { settle_one(row); });
	}
}

void Loop::settle_one(const LoopTask& row) {
	const auto run_id = row.run_id.value_or("");
	const auto task_id = run_id.starts_with(kFederationRun) ? run_id.substr(kFederationRun.size()) : std::string();
	const auto state = task_id.empty() ? std::nullopt : ports_.run_state(task_id);
	if (!state) return lost(row);
	lost_since_.erase(row.reference);
	using Kind = RunState::Kind;
	const auto detail = shared::redact_secrets(state->detail);	//受け手の文は、カードと日報に出る
	switch (state->kind) {
	case Kind::Leased: return;
	case Kind::Queued:
		if (state->has_taker) return;
		//誰も受け取れない作業で、ほかの作業を止めない
		if (!ports_.withdraw(task_id)) {
			++stranded_;
			return;
		}
		store_.release(run_id);
		if (state->declined) paused_until_[row.reference] = now() + kDeclinedPauseMs;
		if (ports_.log) ports_.log("auto-loop: took back " + row.reference + (state->declined ? " (declined)" : " (no runner)"));
		return;
	case Kind::Completed: store_.advance(row, "completed", detail); return;
	case Kind::AlreadyDone: store_.advance(row, "implemented", detail); return;
	case Kind::Failed: store_.advance(row, "failed", detail); return;
	case Kind::Unknown: ask_again(row, {true, ApprovalScope::Other, Basis::Lost, detail, false}); return;
	case Kind::NeedsHuman: ask_again(row, {true, ApprovalScope::Other, Basis::Runner, "受け手が人の判断を求めました。" + detail, false}); return;
	}
}

void Loop::lost(const LoopTask& row) {
	const auto [since, first] = lost_since_.emplace(row.reference, now());
	if (first || now() - since->second < kLostGraceMs) return;
	ask_again(row, {true, ApprovalScope::Other, Basis::Lost, kLostReason, false});
	lost_since_.erase(row.reference);
}

void Loop::ask_again(const LoopTask& row, Verdict verdict) {
	const auto found = find(row.project, row.reference);
	if (!found) {
		//聞く相手の作業が無い。枠を返す
		store_.advance(row, "failed", kGone);
		return;
	}
	const auto& task = *found;
	if (task.status == "done" || task.status == "cancelled") {
		store_.advance(row, "completed", kClosedInActio);
		return;
	}
	//前に承認された範囲を狭めて見せない
	if (const auto before = store_.used_approval(row.run_id.value_or(""))) verdict.scope = before->scope;
	Candidate target = task;
	target.project = row.project;
	store_.ask(target, task_revision(task.title, task.body, task.priority), verdict);
}

// ---- 判断カード ----

void Loop::open_card(const Ask& ask) {
	control_cards::CardSourceItem item;
	item.source_kind = std::string(kCardSourcePrefix) + ask.project;
	item.source_key = ask.id;
	item.card_kind = control_cards::CardKind::human_judgment;
	item.summary = shared::clip_text("オートループ [" + ask.project + "] " + shared::redact_secrets(ask.title) + " (" + scope_label(ask.scope) + ")", control_cards::kSummaryMaxChars);
	item.human_action = human_action(ask);
	item.raised_at = ask.created_at;
	item.project = ask.project;
	if (!ports_.card_link.empty()) item.link = ports_.card_link;
	item.owner_user_id = ports_.card_owner;
	ports_.cards->open(ask.card_id, item, now());
}

//まだ聞く意味があるか。無ければ聞くのをやめる
bool Loop::still_asking(const Ask& ask, const Store::Scope& scope) {
	const auto found = find(ask.project, ask.reference);
	if (!found) {
		store_.withdraw(ask, "", "");
		return false;
	}
	const auto& task = *found;
	const auto version = task_revision(task.title, task.body, task.priority);
	const bool closed = task.status == "done" || task.status == "cancelled";
	if (was_handed_over(ask) && !closed) {
		//渡したことのある作業は、切り替えが切でも結果を人に返す
		if (version == ask.version) return true;
		store_.withdraw(ask, "preflight_needed", ask.reason);
		Candidate target = task;
		target.project = ask.project;
		store_.ask(target, version, {true, ask.scope, ask.basis == name_of(Basis::Lost) ? Basis::Lost : Basis::Runner, ask.reason, false});
		return false;
	}
	if (!closed && is_available(task) && version == ask.version && scope.covers(ask.project, task.category)) return true;
	store_.withdraw(ask, "", "");
	return false;
}

void Loop::sync_cards(const std::function<bool()>& owns) {
	const auto scope = store_.scope();
	for (const auto& ask : store_.asks(Ask::State::Waiting)) {
		if (!owns()) return;
		//読めない間は、出したままにする
		(void)guarded("checking the card of " + ask.reference, [&] {
			const auto card = ports_.cards->find(ask.card_id);
			if (card && card->state != control_cards::CardState::open) {
				//ほかの所で閉じた・破棄したカードは、承認ではない
				store_.withdraw(ask, "declined", "判断カードが返事の無いまま閉じられました。");
				return;
			}
			if (still_asking(ask, scope) && !card) open_card(ask);
		});
	}
	for (const auto& card : ports_.cards->list_open_by_kind_prefix(std::string(kCardSourcePrefix))) {
		const auto ask = store_.find_ask_by_card(card.id);
		if (!ask || ask->state != Ask::State::Waiting) ports_.cards->close(card.id, "source_resolved", now());
	}
}

void Loop::open_queued(const std::function<bool()>& owns) {
	const auto scope = store_.scope();
	auto waiting = store_.asks(Ask::State::Waiting).size();
	for (const auto& ask : store_.asks(Ask::State::Queued)) {
		if (!owns() || waiting >= static_cast<std::size_t>(kCardLimit)) return;
		(void)guarded("asking about " + ask.reference, [&] {
			if (!still_asking(ask, scope) || !store_.begin_waiting(ask.id, kCardLimit)) return;
			++waiting;
			open_card(ask);
		});
	}
}

AnswerResult Loop::answer(const std::string& card_id, const std::string& text, const std::string& actor) {
	using Kind = AnswerResult::Kind;
	const auto ask = store_.find_ask_by_card(card_id);
	if (!ask) return {Kind::NotFound};
	if (ask->state != Ask::State::Waiting) return {Kind::NotOpen};
	const auto decision = read_answer(text);
	if (decision == Decision::Unclear) return {Kind::Unclear};
	const bool approved = decision == Decision::Approve;
	if (!store_.decide(ask->id, approved, text, actor)) return {Kind::NotOpen};
	ports_.cards->close(card_id, std::string(approved ? "approved_by:" : "declined_by:") + shared::clip_text(actor, 100), now());
	return {approved ? Kind::Approved : Kind::Declined};
}

// ---- 選んで渡す ----

void Loop::select(const std::function<bool()>& owns) {
	const auto scope = store_.scope();
	if (!scope.any()) return;
	store_.register_day();
	Round round;
	round.stampede = scope.stampede;
	round.limit = loop_limit(scope.stampede, ports_.configured_limit()) + stranded_;
	if (!scope.stampede && !can_reserve(round.limit, store_.slots_used())) return;
	//受け手のいないプロジェクトの作業は、読みも点検もしない (人にも聞かない)
	std::map<std::string, std::string> takers;
	std::vector<Candidate> found;
	for (const auto& project : ports_.linked_projects()) {
		if (!scope.stampede && scope.categories.empty() && !scope.projects.contains(project)) continue;
		const auto provider = ports_.taker(project);
		if (!provider) continue;
		takers[project] = *provider;
		(void)guarded("reading the tasks of " + project, [&] {
			for (auto& task : ports_.list(project)) found.push_back(std::move(task));
		});
	}
	if (!owns()) return;
	resume(takers, round, owns);
	if (found.empty() || !owns()) return;
	const auto ordered = scope.stampede ? order_stampede(found) : order_candidates(found, scope.projects, scope.categories);
	for (const auto& candidate : ordered) {
		//突撃を切り替えたら、並びと枠が変わるので次の回から
		if (!owns() || store_.scope().stampede != round.stampede) return;
		if (!can_reserve(round.limit, store_.slots_used()) && (!round.stampede || round.inspections <= 0)) return;
		(void)guarded("handling " + candidate.reference, [&] { handle(candidate, takers.at(candidate.project), round, owns); });
	}
}

//渡したことのある作業は、受け手が Actio に着手の印を付けていて、普段の並びには出てこない。人が承認したら、印に関わらず渡す
void Loop::resume(const std::map<std::string, std::string>& takers, Round& round, const std::function<bool()>& owns) {
	for (const auto& ask : store_.ready_again()) {
		if (!owns() || !can_reserve(round.limit, store_.slots_used())) return;
		const auto taker = takers.find(ask.project);
		if (taker == takers.end() || paused_until_.contains(ask.reference)) continue;
		(void)guarded("handing over " + ask.reference, [&] {
			const auto task = find(ask.project, ask.reference);
			if (!task || task->status == "done" || task->status == "cancelled") {
				store_.forget(ask.reference);
				return;
			}
			const auto version = task_revision(task->title, task->body, task->priority);
			if (version != ask.version) return ask_about_change(*task, version, ask);
			hand_over(*task, version, taker->second, ask, round.limit);
		});
	}
}

//人の返事の後に中身が変わった作業は、AI が要らないと見ても人に聞く
void Loop::ask_about_change(const TaskDetail& task, const std::string& version, const Ask& before) {
	std::string reason = was_handed_over(before) ? before.reason + "\n" + kChanged : std::string(kChanged);
	if (before.answer) reason += "\n前の返事: " + shared::clip_text(shared::redact_secrets(*before.answer), 300);
	store_.ask(task, version, {true, before.scope, before.basis == name_of(Basis::Lost) ? Basis::Lost : before.basis == name_of(Basis::Runner) ? Basis::Runner : Basis::Unsure, reason, false});
}

void Loop::handle(const Candidate& candidate, const std::string& provider, Round& round, const std::function<bool()>& owns) {
	const auto row = store_.task(candidate.reference);
	if ((row && row->run_id) || paused_until_.contains(candidate.reference) || store_.live_ask(candidate.reference)) return;
	const auto usable = [&](const TaskDetail& task) { return owns() && is_available(task) && store_.scope().covers(task.project, task.category); };
	auto task = ports_.read(candidate.project, candidate.reference);
	if (!usable(task)) return;
	const auto version = task_revision(task.title, task.body, task.priority);
	const auto phase = row && row->version == version ? row->phase : std::string();
	if (phase == "implemented" || phase == "declined") return;
	if (phase.empty()) {
		if (const auto before = store_.earlier_say(task.reference); before && before->version != version) return ask_about_change(task, version, *before);
	}
	const auto approval = phase == "preflight_confirmed" ? store_.approval(task.reference, version) : std::nullopt;
	if (!approval && phase != "preflight_ready") {
		if (round.inspections <= 0) return;
		const auto verdict = judge(task, round);
		if (!verdict || !owns()) return;
		//点検の間に中身や切り替えが変わっていたら、次の回にやり直す
		task = ports_.read(candidate.project, candidate.reference);
		if (!usable(task) || task_revision(task.title, task.body, task.priority) != version) return;
		if (verdict->needs_human) {
			store_.ask(task, version, *verdict);
			return;
		}
		store_.record(task, version, "preflight_ready", verdict->reason);
	}
	//TS 版が残した点検済みの印は、言葉の規則を通っていない
	if (const auto rule = approval ? std::nullopt : match_rules(task.title, task.body)) {
		store_.ask(task, version, *rule);
		return;
	}
	if (can_reserve(round.limit, store_.slots_used())) hand_over(task, version, provider, approval, round.limit);
}

std::optional<Verdict> Loop::judge(const TaskDetail& task, Round& round) {
	const auto full = [&] { return store_.asks(Ask::State::Waiting).size() + store_.asks(Ask::State::Queued).size() >= static_cast<std::size_t>(kCardLimit); };
	//AI が使えず、人に聞くカードも埋まっている間は、点検のしようが無い
	if (now() < judge_after_ && full()) {
		round.inspections = 0;
		return std::nullopt;
	}
	--round.inspections;
	auto verdict = ports_.inspect(task.title, task.body);
	if (!verdict.ai_down) {
		judge_after_ = 0;
		return verdict;
	}
	judge_after_ = now() + kJudgePauseMs;
	round.inspections = 0;	//同じ理由で続けて失敗させない
	return full() ? std::nullopt : std::optional(std::move(verdict));
}

void Loop::hand_over(const TaskDetail& task, const std::string& version, const std::string& provider, const std::optional<Ask>& approval, std::int64_t limit) {
	const auto run_id = store_.reserve(task, version, limit, approval);
	if (!run_id) return;
	std::optional<federation::TaskApproval> mark;
	if (approval) mark = federation::TaskApproval{approval->card_id, approval->scope, approval->answer.value_or(""), approval->answered_by.value_or(""), approval->answered_at.value_or(0)};
	std::string task_id;
	try {
		task_id = ports_.submit(task, provider, mark);
	} catch (const std::exception&) {
		//投げたときは積まれていない
		store_.release(*run_id);
		throw;
	}
	store_.attach(*run_id, task_id);
	if (ports_.log) ports_.log("auto-loop: queued " + task.reference + " as " + task_id + (approval ? " (approved)" : ""));
}

} // namespace concordia::auto_loop
