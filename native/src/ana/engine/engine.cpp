// Domain: ana-engine
#include "ana/engine/engine.hpp"

#include "ana/contract/cbor.hpp"

#include <algorithm>

namespace concordia::ana {

namespace {

bool contains(const std::vector<std::string>& list, const std::string& value) { return std::ranges::find(list, value) != list.end(); }

std::string joined(const std::vector<std::string>& list) {
	std::string out;
	for (const auto& item : list) out += (out.empty() ? "" : "、") + item;
	return out;
}

} // namespace

std::string_view name_of(AnswerOutcome value) {
	constexpr std::string_view names[] = {"allowed", "denied", "held", "expired", "replayed", "cancelling", "not-found", "unverified", "forbidden", "conflict",
		"superseded", "stale"};
	return names[static_cast<std::size_t>(value)];
}

Engine::Engine(EngineDeps deps) : deps_(std::move(deps)) {}

void Engine::add_flow(FlowDefinition flow) {
	const std::scoped_lock lock(flows_mutex_);
	auto name = flow.flow;
	flows_.insert_or_assign(std::move(name), std::move(flow));
}

void Engine::remove_flow(const std::string& name) {
	const std::scoped_lock lock(flows_mutex_);
	flows_.erase(name);
}

std::vector<FlowDefinition> Engine::flows() const {
	const std::scoped_lock lock(flows_mutex_);
	std::vector<FlowDefinition> out;
	for (const auto& [name, flow] : flows_) out.push_back(flow);
	return out;
}

void Engine::commit(const std::function<void(LedgerTx&)>& body) {
	deps_.store.transact([this, &body](LedgerTx& tx) {
		if (tx.lease().generation != generation_) throw Lost();
		body(tx);
	});
	if (deps_.changed) deps_.changed();
}

void Engine::note(LedgerTx& tx, const std::string& run, std::string_view kind, Json body) { tx.append({0, now(), run, std::string(kind), std::move(body)}); }

const FlowDefinition& Engine::flow_of(LedgerTx& tx, const Run& run) {
	const std::scoped_lock lock(flows_mutex_);
	if (const auto found = pinned_.find(run.flow_digest); found != pinned_.end()) return found->second;
	const auto body = ledger::flow_json(tx, run.flow_digest);
	if (!body) throw std::runtime_error("ana engine: 固定したフローの定義が無い: " + run.flow);
	auto flow = parse_flow(*body);
	if (!flow) throw std::runtime_error("ana engine: 固定したフローの定義が読めない: " + flow.error().text());
	return pinned_.emplace(run.flow_digest, std::move(*flow)).first->second;	//map なので、後の追加で参照は動かない
}

const FlowState& Engine::state_of(LedgerTx& tx, const Run& run) {
	const FlowState* state = flow_of(tx, run).state(run.state);
	if (state == nullptr) throw std::runtime_error("ana engine: 定義に無い状態: " + run.state);
	return *state;
}

Engine::Fixed Engine::fix(const std::string& project, const FlowDefinition& flow) const {
	Fixed out;
	const auto fix_one = [&](const std::string& at, const std::string& subject) {
		if (out.pins.contains(subject)) return;
		auto pin = deps_.services.resolve(project, subject);
		if (!pin) {
			out.errors.push_back({at, pin.error()});
			return;
		}
		out.actions[subject] = deps_.services.action(*pin);
		out.pins.emplace(subject, std::move(*pin));
	};
	for (const auto& state : flow.states) {
		const auto at = "flow." + state.id;
		if (state.ask) fix_one(at, *state.ask);
		if (state.fallback.read_subject) fix_one(at, *state.fallback.read_subject);
	}
	if (!out.errors.empty()) return out;
	out.errors = check_flow(flow, [&out](std::string_view subject) -> const Action* {
		const auto found = out.actions.find(std::string(subject));
		return found == out.actions.end() ? nullptr : found->second.get();
	});
	for (const auto& state : flow.states) {
		if (!state.ask) continue;
		const auto action = out.actions.find(*state.ask);
		if (action == out.actions.end() || !action->second || !action->second->exec.write) continue;
		//人の登録で範囲を縛った仕事は、登録が許可にあたる (開いている提供者だけ)
		if (!action->second->auth.human_approval && deps_.services.registered_writes(out.pins.at(*state.ask).service)) continue;
		//ほかの書込は、宣言が求めていなくても人の判断を付ける。実サービスの書込は、承認の独立検証が決まるまで開かない
		if (!state.decision) out.errors.push_back({"flow." + state.id + ".decision", "書込には人の判断が要る"});
		if (!deps_.services.approved_writes(out.pins.at(*state.ask).service)) out.errors.push_back({"flow." + state.id, "このサービスへの書込はまだ有効にしていない"});
	}
	return out;
}

void Engine::begin(const std::string& owner) {
	const auto resume = [this, &owner](LedgerTx& tx) {
		const auto generation = tx.lease().generation + 1;
		tx.set_lease({generation, owner});
		for (const auto& raw : ledger::catalogs(tx)) {
			if (auto catalog = parse_catalog(raw)) deps_.services.restore(std::move(*catalog));
		}
		for (auto& kick : ledger::unresolved(tx)) {
			//送った記録だけがあるものは、届いたか分からない
			if (kick.observation == KickObservation::sent) kick.observation = KickObservation::unknown;
			kick.probe_at = now();
			ledger::save(tx, kick);
		}
		note(tx, {}, "engine.begun", {{"generation", generation}});
		generation_ = generation;
	};
	deps_.store.transact(resume);
	sessions_lost();
}

std::expected<Started, StartFailure> Engine::start(const StartRequest& request) {
	const auto fail = [](std::string code, std::string message, std::vector<ContractError> errors = {}) {
		return std::unexpected(StartFailure{std::move(code), std::move(message), std::move(errors)});
	};
	std::optional<FlowDefinition> flow;
	{
		const std::scoped_lock lock(flows_mutex_);
		if (const auto found = flows_.find(request.flow); found != flows_.end()) flow = found->second;
	}
	if (!flow) return fail("unknown-flow", "登録の無いフロー: " + request.flow);
	if (request.flow_digest && *request.flow_digest != flow->digest) return fail("conflict", "確かめた後に、動かす版が変わった");
	if (!is_id(request.project) || !is_id(request.start_key)) return fail("invalid", "project か startKey の形が違う");
	const bool by_person = request.by == "person";
	if (by_person && (!request.person.verified || !deps_.roles(request.person.id, kOperatorRole, request.project))) {
		return fail("forbidden", "この人はこのプロジェクトのフローを始められない");
	}
	if (!(by_person ? flow->by_person : request.by == "schedule" ? flow->by_schedule : request.by == "event" && !flow->on.empty())) {
		return fail("invalid", "このフローはこのきっかけでは始められない: " + request.by);
	}
	//同じ開始要求は、提供者が今つながらなくても、前に始めた run を返す
	std::optional<Started> started;
	std::optional<StartFailure> refused;
	const auto known_start = [&](LedgerTx& tx) {
		std::optional<std::string> known;
		if (request.event_pin) {
			if (const auto record = tx.load("event-chain", request.start_key)) known = record->at("run").get<std::string>();
		} else {
			known = ledger::run_of_start(tx, deps_.policy.tenant, request.project, flow->flow, request.start_key);
		}
		if (!known) return false;
		auto run = ledger::run(tx, *known);
		if (!run || run->tenant != deps_.policy.tenant || run->project != request.project || run->flow != request.flow ||
			run->inputs != request.inputs || run->entity != request.entity || (request.flow_digest && run->flow_digest != *request.flow_digest) || (by_person && run->requester != request.person.id)) refused = StartFailure{"conflict", "同じ開始の鍵で、別の入力の run がある", {}};
		else started = Started{std::move(*run), true};
		return true;
	};
	deps_.store.transact([&known_start](LedgerTx& tx) { (void)known_start(tx); });
	if (refused) return std::unexpected(std::move(*refused));
	if (started) return std::move(*started);

	if (flow->once_per_entity && !is_id(request.entity)) return fail("invalid", "対象 (entity) が要る");
	if (flow->publication && !request.publication) return fail("invalid", "公開の対象 (repo と ref) が要る");
	if (auto error = check_values(flow->inputs, request.inputs, "inputs")) return fail("invalid", error->text());

	auto fixed = fix(request.project, *flow);
	if (!fixed.errors.empty()) return fail("unready", "フローが今の宣言と許可に合わない", std::move(fixed.errors));
	if (request.event_pin && (request.event_pin->tenant != deps_.policy.tenant || request.event_pin->digest != flow->digest || request.event_pin->actions != fixed.pins)) {
		return fail("conflict", "承認した定義か提供元が変わった");
	}
	if (!by_person && std::ranges::any_of(fixed.actions, [](const auto& item) { return item.second->auth.person; })) {
		return fail("invalid", "本人の操作が要る主題を含むので、人が始める必要がある");
	}

	//完了条件の一つ一つに、フローのどの結論が当たるかを決めておく
	std::map<std::string, std::string> criteria;
	if (request.basis) {
		if (request.basis->tenant != deps_.policy.tenant || request.basis->project != request.project) return fail("invalid", "別の組織かプロジェクトのタスク");
		if (!request.basis->preconditions.empty() && !(request.preconditions_confirmed && by_person)) {
			return fail("needs-confirmation", "始める人が確かめる前提がある: " + joined(request.basis->preconditions));
		}
		if (request.basis->needs_human_mapping && request.criteria.empty()) return fail("needs-mapping", "完了条件が一意に読めない。人が条件とフローの結論の対応を決める");
		for (const auto& criterion : request.basis->criteria) {
			const auto given = request.criteria.find(criterion.id);
			const auto& to = given == request.criteria.end() ? criterion.id : given->second;
			if (std::ranges::find(flow->criteria, to, &CriterionBinding::criterion) == flow->criteria.end()) {
				return fail("needs-mapping", "完了条件に当たるフローの結論が無い: " + criterion.id);
			}
			criteria.emplace(criterion.id, to);
		}
	}

	const auto create = [&](LedgerTx& tx) {
		const auto& tenant = deps_.policy.tenant;
		if (known_start(tx)) return;
		std::optional<Work> work;
		if (request.basis) {
			if (const auto known = ledger::work_of_task(tx, tenant, request.project, request.basis->task_id)) work = ledger::work(tx, *known);
		}
		if (work && work->publication != request.publication) {
			refused = StartFailure{"invalid", "この仕事に固定した公開の対象と違う", {}};
			return;
		}
		Run run;
		run.id = deps_.new_id("run");
		if (request.event_pin) tx.save("event-chain", request.start_key, {{"run", run.id}, {"actor", request.event_pin->actor_hash}}, {});
		if (!work) work = Work{deps_.new_id("work"), tenant, request.project, request.title, {}, request.publication, true, {}, now()};
		run.parent = work->last_run;
		if (request.basis) work->basis = request.basis;
		work->last_run = run.id;
		ledger::save(tx, *work);
		run.work = work->id;
		run.tenant = tenant;
		run.project = request.project;
		run.flow = flow->flow;
		run.flow_rev = flow->rev;
		run.flow_digest = flow->digest;
		run.start_key = request.start_key;
		run.entity = request.entity;
		run.started_by = request.by;
		run.requester = by_person ? request.person.id : "";
		run.replay_of = request.replay_of;
		run.root = deps_.new_id("root");
		run.inputs = request.inputs;
		run.pins = fixed.pins;
		run.criteria = criteria;
		run.created_at = run.updated_at = now();
		ledger::keep_flow(tx, *flow);
		for (const auto& [subject, pin] : fixed.pins) {
			if (const auto catalog = deps_.services.catalog(pin.decl_rev)) ledger::keep_catalog(tx, *catalog);
		}
		ledger::save(tx, run);
		note(tx, run.id, "run.started", {{"flow", run.flow}, {"rev", run.flow_rev}, {"by", run.started_by}, {"work", run.work}, {"parent", run.parent}});
		if (request.basis && !request.basis->preconditions.empty()) note(tx, run.id, "preconditions.confirmed", {{"by", request.person.id}});
		enter(tx, run, flow->initial);
		started = Started{std::move(run), false};
	};
	try {
		commit(create);
	} catch (const UniqueConflict& conflict) {
		return fail("busy", conflict.scope() == "run.entity" ? "同じ対象の run が進行中" : "この仕事の run が進行中");
	}
	if (refused) return std::unexpected(std::move(*refused));
	return std::move(*started);
}

void Engine::enter(LedgerTx& tx, Run& run, const std::string& to) {
	const FlowState* state = flow_of(tx, run).state(to);
	if (state == nullptr) throw std::runtime_error("ana engine: 定義に無い行き先: " + to);
	run.state = to;
	++run.state_revision;
	run.active_kick.clear();
	run.step = Step{};
	run.step.id = deps_.new_id("step");
	run.step.state = to;
	run.step.entered_at = now();
	note(tx, run.id, "step.entered", {{"state", to}, {"step", run.step.id}});
	if (state->end) return finish(tx, run, *state->end);
	if (++run.visits[to] > state->max_visits) return hold(tx, run, RunStatus::blocked, "loop-limit", "同じ工程に入れる回数の上限に達した: " + state->summary);
	move(run, RunStatus::running, {}, {});
	if (!state->ask) return open_decision(tx, run, *state, nullptr);

	const Pin& pin = run.pins.at(*state->ask);
	const auto action = deps_.services.action(pin);
	if (!action) return hold(tx, run, RunStatus::blocked, "pin-lost", "固定した宣言を引けない: " + pin.subject);
	auto args = arguments(run, *state, *action);
	if (!args) return hold(tx, run, RunStatus::blocked, "bad-input", args.error().text());
	run.step.pin = pin;
	run.step.args = std::move(*args);
	run.step.idem = deps_.new_id("idem");
	const auto hash = input_hash({run.tenant, run.project, "concordia", action->auth.person ? run.requester : "service", run.id, run.step.id, pin, run.step.args});
	if (!hash) return hold(tx, run, RunStatus::blocked, "bad-input", hash.error().text());
	run.step.input_hash = *hash;
	if (const auto before = inherited(tx, run, *action)) {
		note(tx, run.id, "step.inherited", {{"state", to}, {"kick", before->id}, {"run", before->run}});
		return take_success(tx, run, *state, *before);
	}
	prepare(tx, run, *state);
}

std::expected<Json, ContractError> Engine::arguments(const Run& run, const FlowState& state, const Action& action) const {
	Json args = Json::object();
	for (const auto& [name, binding] : state.with) {
		//省略できる値が無いのは、欠けのまま渡す (必須の欠けは下の検査で見つかる)
		if (auto value = value_of(run, binding)) args[name] = std::move(*value);
	}
	if (auto error = check_values(action.needs, args, "args")) return std::unexpected(std::move(*error));
	return args;
}

std::optional<Json> Engine::value_of(const Run& run, const Binding& binding) {
	if (binding.source == Binding::Source::constant || binding.source == Binding::Source::written) return Json(binding.name);
	const Json& from = binding.source == Binding::Source::input ? run.inputs : run.refs;
	const auto found = from.find(binding.name);
	return found == from.end() ? std::nullopt : std::optional(*found);
}

Json Engine::outputs_of(const Run& run, const FlowDefinition& flow) {
	Json out = Json::object();
	if (run.status != RunStatus::completed) return out;
	for (const auto& [name, output] : flow.outputs) {
		if (auto value = value_of(run, output.from)) out[name] = std::move(*value);
	}
	return out;
}

void Engine::mark_met(Run& run, const FlowDefinition& flow, const std::string& state, const std::string& outcome, const std::string& revision) {
	for (const auto& criterion : flow.criteria) {
		if (criterion.state != state) continue;
		run.met.erase(criterion.criterion);
		if (criterion.outcome == outcome) run.met[criterion.criterion] = revision;
	}
}

std::optional<Kick> Engine::inherited(LedgerTx& tx, const Run& run, const Action& action) const {
	if (!action.exec.write || run.parent.empty()) return std::nullopt;
	for (auto& kick : ledger::kicks_of_work(tx, run.work)) {
		if (kick.run == run.id || !kick.result || kick.result->status != ExecStatus::succeeded || kick.result->effect != Effect::committed) continue;
		//説明だけの改訂で宣言の版が変わっても、同じ機能の同じ版に同じ物を頼んだなら、もう済んでいる
		const Pin& now_pin = *run.step.pin;
		const bool same = kick.pin.service == now_pin.service && kick.pin.subject == now_pin.subject && kick.pin.version == now_pin.version;
		if (same && kick.args == run.step.args) return std::move(kick);
	}
	return std::nullopt;
}

void Engine::prepare(LedgerTx& tx, Run& run, const FlowState& state) {
	const auto action = deps_.services.action(*run.step.pin);
	if (approval_need(state, action.get()).required) return open_decision(tx, run, state, nullptr);
	issue(tx, run, nullptr, now());
}

Kick Engine::issue(LedgerTx& tx, Run& run, Approval* approval, std::int64_t send_after, const std::string& parent) {
	const auto action = deps_.services.action(*run.step.pin);
	Kick kick;
	kick.id = deps_.new_id("kick");
	kick.work = run.work;
	kick.run = run.id;
	kick.step = run.step.id;
	kick.state = run.state;
	kick.root = run.root;
	kick.parent = parent;
	kick.previous = run.step.previous;
	kick.tenant = run.tenant;
	kick.project = run.project;
	kick.pin = *run.step.pin;
	kick.args = run.step.args;
	kick.attempt = run.step.attempt;
	kick.idem = run.step.idem;
	kick.input_hash = run.step.input_hash;
	if (const auto work = ledger::work(tx, run.work); work && work->basis) kick.task_revision = work->basis->revision;
	if (action && action->auth.person) kick.operator_id = run.requester;
	kick.send_after = send_after;
	kick.created_at = now();
	if (approval != nullptr) {
		kick.approval = approval->id;
		approval->kick = kick.id;
		approval->state = Approval::State::ready;
		ledger::save(tx, *approval);
	}
	run.active_kick = kick.id;
	run.step.lost_at.reset();
	run.step.probes = 0;
	run.updated_at = now();
	ledger::save(tx, kick);
	ledger::save(tx, run);
	note(tx, run.id, "kick.prepared", {{"kick", kick.id}, {"subject", kick.pin.subject}, {"attempt", kick.attempt}, {"previous", kick.previous}});
	return kick;
}

GateVerdict Engine::completion(LedgerTx& tx, const Run& run, const FlowDefinition& flow) const {
	const auto stop = [](std::string message) { return GateVerdict{false, GateVerdict::Next::blocked, std::move(message)}; };
	std::vector<std::string> missing;
	for (const auto& criterion : flow.criteria) {
		if (!run.met.contains(criterion.criterion)) missing.push_back(criterion.criterion);
	}
	const auto work = ledger::work(tx, run.work);
	bool outdated = false;
	if (work && work->basis) {
		for (const auto& criterion : work->basis->criteria) {
			const auto mapped = run.criteria.find(criterion.id);
			const auto met = mapped == run.criteria.end() ? run.met.end() : run.met.find(mapped->second);
			if (met == run.met.end()) missing.push_back(criterion.id);
			else outdated |= met->second != work->basis->revision;
		}
	}
	if (!missing.empty()) return stop("完了条件が揃っていない: " + joined(missing));
	if (outdated) return stop("仕事を頼んだ後にタスクの条件が変わった。新しい条件は確かめていない");
	if (!flow.publication) return {true, {}, {}};
	if (!deps_.gate) return stop("公開の証跡を確かめる口が無い");
	const auto bundle = ledger::evidence(tx, *work);
	//証跡どうしが揃っていても、この run の変更のものでなければ使わない
	const auto differs = [&run](const Binding& binding, const std::string& seen) { return value_of(run, binding) != Json(seen); };
	const auto& ours = *flow.publication;
	if ((bundle.transfer && (differs(ours.change, bundle.transfer->change_id) || differs(ours.head, bundle.transfer->local_head_sha))) ||
		(bundle.review && (differs(ours.pr, bundle.review->pr_id) || differs(ours.head, bundle.review->submitted_head_sha))) ||
		(bundle.publication && differs(ours.pr, bundle.publication->pr_id))) {
		return stop("この run が作って出した変更とは別の変更の証跡が届いている");
	}
	return deps_.gate(bundle);
}

void Engine::finish(LedgerTx& tx, Run& run, RunStatus end) {
	const auto& flow = flow_of(tx, run);
	const auto& summary = flow.state(run.state)->summary;
	if (end != RunStatus::completed) return settle(tx, run, end, "flow", summary);
	const auto verdict = completion(tx, run, flow);
	if (verdict.complete) return settle(tx, run, end, "done", summary);
	if (verdict.next == GateVerdict::Next::wait) return hold(tx, run, RunStatus::waiting_person, "publication", verdict.message);
	hold(tx, run, RunStatus::blocked, "incomplete", verdict.message);
}

void Engine::settle(LedgerTx& tx, Run& run, RunStatus end, std::string reason, std::string message) {
	run.status = end;
	run.paused_from.reset();
	run.reason = std::move(reason);
	run.message = std::move(message);
	run.active_kick.clear();
	run.finished_at = run.updated_at = now();
	//答えられなくなった判断を閉じる
	if (auto decision = ledger::decision(tx, run.step.decision); decision && decision->status == DecisionStatus::open) {
		decision->status = DecisionStatus::superseded;
		decision->settled_at = now();
		ledger::save(tx, *decision);
	}
	ledger::save(tx, run);
	if (end == RunStatus::completed) {
		if (auto work = ledger::work(tx, run.work)) {
			work->open = false;
			ledger::save(tx, *work);
		}
	}
	note(tx, run.id, "run." + std::string(name_of(end)), {{"reason", run.reason}, {"message", run.message}});
}

void Engine::move(Run& run, RunStatus status, std::string reason, std::string message) {
	if (run.status == RunStatus::paused) run.paused_from = status;
	else run.status = status;
	run.reason = std::move(reason);
	run.message = std::move(message);
}

void Engine::hold(LedgerTx& tx, Run& run, RunStatus status, std::string reason, std::string message) {
	//取消中の run は人の待ちへ戻さない
	move(run, run.cancel ? RunStatus::blocked : status, std::move(reason), std::move(message));
	run.updated_at = now();
	ledger::save(tx, run);
	note(tx, run.id, "run.held", {{"status", std::string(name_of(status))}, {"reason", run.reason}, {"message", run.message}});
}

void Engine::rebase(const std::string& work_id, const TaskBasis& basis) {
	commit([&](LedgerTx& tx) {
		auto work = ledger::work(tx, work_id);
		if (!work || !work->open || !work->basis || *work->basis == basis) return;
		if (work->basis->task_id != basis.task_id || work->basis->project != basis.project) throw std::invalid_argument("ana engine: 別の task の条件");
		work->basis = basis;
		ledger::save(tx, *work);
		note(tx, work->last_run, "work.rebased", {{"revision", basis.revision}});
	});
	//開いている判断の置き換えは drive() が行う (答える前にも見直す)
}

std::optional<ContractError> Engine::add_evidence(const std::string& work_id, const Json& part) {
	auto incoming = parse_publication_bundle(part);
	if (!incoming) return incoming.error();
	std::optional<ContractError> refused;
	commit([&](LedgerTx& tx) {
		const auto work = ledger::work(tx, work_id);
		if (!work || !work->publication) {
			refused = ContractError{"workId", "公開の対象を固定した仕事ではない"};
			return;
		}
		if (incoming->work_id != work_id || incoming->target != *work->publication) {
			refused = ContractError{"target", "仕事に固定した対象と違う"};
			return;
		}
		auto bundle = ledger::evidence(tx, *work);
		if (incoming->transfer) bundle.transfer = std::move(incoming->transfer);
		if (incoming->review) bundle.review = std::move(incoming->review);
		if (incoming->publication) bundle.publication = std::move(incoming->publication);
		if (incoming->remote) bundle.remote = std::move(incoming->remote);
		ledger::save_evidence(tx, bundle);
		note(tx, work->last_run, "evidence.added");
		auto run = ledger::run(tx, work->last_run);
		//証跡待ちで終端の手前に居る run は、揃ったかを見直す
		if (!run || run->reason != "publication") return;
		if (run->cancel) settle_cancel(tx, *run);
		else if (run->status == RunStatus::waiting_person) finish(tx, *run, RunStatus::completed);
	});
	return refused;
}

bool Engine::may_operate(const Run& run, const Person& person) const {
	return person.verified && (person.id == run.requester || deps_.roles(person.id, kOperatorRole, run.project));
}

Acted Engine::act(const std::string& run_id, const Person& person, const std::function<std::optional<std::string>(LedgerTx&, Run&)>& body) {
	Acted out = std::unexpected("run が無い");
	commit([&](LedgerTx& tx) {
		auto run = ledger::run(tx, run_id);
		if (!run) return;
		if (!may_operate(*run, person)) {
			note(tx, run_id, "action.rejected", {{"person", person.id}, {"verified", person.verified}});
			out = std::unexpected("この人はこの run を操作できない");
			return;
		}
		if (is_terminal(run->status)) {
			out = std::unexpected("この run は終わっている");
			return;
		}
		if (auto refused = body(tx, *run)) out = std::unexpected(std::move(*refused));
		else out = std::move(*run);
	});
	return out;
}

Acted Engine::cancel(const std::string& run_id, const Person& person, const std::string& reason) {
	return act(run_id, person, [&](LedgerTx& tx, Run& run) -> std::optional<std::string> {
		if (!is_name(reason)) return "取消の理由の名前が要る";
		request_cancel(tx, run, person.id, reason);
		return std::nullopt;
	});
}

Acted Engine::pause(const std::string& run_id, const Person& person) {
	return act(run_id, person, [&](LedgerTx& tx, Run& run) -> std::optional<std::string> {
		if (run.cancel) return "取消中";
		if (run.status == RunStatus::paused) return std::nullopt;
		run.paused_from = run.status;
		run.status = RunStatus::paused;
		run.updated_at = now();
		ledger::save(tx, run);
		note(tx, run.id, "run.paused", {{"person", person.id}});
		return std::nullopt;
	});
}

Acted Engine::resume(const std::string& run_id, const Person& person) {
	return act(run_id, person, [&](LedgerTx& tx, Run& run) -> std::optional<std::string> {
		if (run.status != RunStatus::paused) return "一時停止していない";
		run.status = run.paused_from.value_or(RunStatus::running);
		run.paused_from.reset();
		run.updated_at = now();
		ledger::save(tx, run);
		note(tx, run.id, "run.resumed", {{"person", person.id}});
		//終端の手前で止めていたなら、その間に届いた証跡で見直す
		if (const auto& state = state_of(tx, run); state.end) {
			finish(tx, run, *state.end);
			return std::nullopt;
		}
		resolve(tx, run);	//止めていた間に確定した結果を、ここで一度だけ使う
		return std::nullopt;
	});
}

Acted Engine::recheck(const std::string& run_id, const Person& person) {
	return act(run_id, person, [&](LedgerTx& tx, Run& run) -> std::optional<std::string> {
		if (run.status == RunStatus::paused) return "一時停止中。先に再開する";
		note(tx, run.id, "run.rechecked", {{"person", person.id}, {"reason", run.reason}});
		if (run.conflict) {
			run.conflict->checking = true;	//提供者への聞き直しは drive() が行う
			ledger::save(tx, run);
			return std::nullopt;
		}
		if (run.cancel && run.reason == "publication") {
			settle_cancel(tx, run);
			return std::nullopt;
		}
		const auto& state = state_of(tx, run);
		if (state.end) {
			finish(tx, run, *state.end);
			return std::nullopt;
		}
		auto kick = ledger::kick(tx, run.active_kick);
		if (!kick || (kick->waiting_to_send() && run.status != RunStatus::blocked)) return "確かめ直すものが無い";
		run.step.lost_at.reset();
		run.step.probes = 0;
		run.step.reissues = 0;
		run.status = run.cancel ? RunStatus::cancelling : RunStatus::running;
		run.reason.clear();
		run.message.clear();
		if (kick->waiting_to_send()) {
			ledger::save(tx, run);	//権限と許可は、送る直前にもう一度確かめる
			return std::nullopt;
		}
		if (kick->observation != KickObservation::terminal && kick->disposition == KickDisposition::none) {
			kick->refused.clear();
			kick->probe_at = now();
			ledger::save(tx, *kick);
			ledger::save(tx, run);
			return std::nullopt;
		}
		if (state.repoll && kick->result && contains(state.repoll->on, kick->result->outcome.value_or(""))) run.step.rounds = -1;	//次の読み直しを 1 回目に数える
		resolve(tx, run);
		return std::nullopt;
	});
}

Acted Engine::reauthenticate(const std::string& run_id, const Person& person) {
	return act(run_id, person, [&](LedgerTx& tx, Run& run) -> std::optional<std::string> {
		if (run.status == RunStatus::paused || run.reason != "reauth") return "再認証を待っていない";
		if (person.id != run.requester) return "委譲の本人ではない";
		auto kick = ledger::kick(tx, run.active_kick);
		note(tx, run.id, "run.reauthenticated", {{"person", person.id}});
		run.status = run.cancel ? RunStatus::cancelling : RunStatus::running;
		run.reason.clear();
		run.message.clear();
		if (kick && kick->waiting_to_send() && !approval_holds(tx, run, state_of(tx, run), *kick)) return std::nullopt;
		if (kick && kick->unresolved()) {
			kick->probe_at = now();
			ledger::save(tx, *kick);
		}
		ledger::save(tx, run);
		resolve(tx, run);
		return std::nullopt;
	});
}

void Engine::sessions_lost() {
	commit([&](LedgerTx& tx) {
		note(tx, {}, "sessions.lost");
		if (deps_.policy.approval_survives_disconnect) return;	//送る直前に委譲が無いことが分かり、再認証待ちになる
		for (auto& kick : ledger::outbox(tx)) {
			auto run = ledger::run(tx, kick.run);
			if (kick.operator_id.empty() || kick.approval.empty() || !run || run->active_kick != kick.id) continue;
			const auto approval = ledger::approval(tx, kick.approval);
			auto decision = ledger::decision(tx, approval->decision);
			withdraw(tx, kick);
			supersede(tx, *run, *decision, "本人の認証が失効した");
		}
	});
}

} // namespace concordia::ana
