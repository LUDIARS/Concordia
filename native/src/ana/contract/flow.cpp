// Domain: ana-engine
#include "ana/contract/flow.hpp"

#include "ana/contract/cbor.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <set>

namespace concordia::ana {

namespace {

constexpr std::size_t kMaxStates = 64;
constexpr std::int64_t kMinEveryMs = 60000;
constexpr std::int64_t kMaxEveryMs = 31 * kMaxDurationMs;
constexpr std::size_t kMaxWrittenBytes = std::size_t{16} * 1024;
constexpr std::size_t kMaxWrittenTotal = std::size_t{32} * 1024;

bool result_key(std::string_view key) {
	return key == "timed_out" || is_name(key);
}

//行き先を分けられる、失敗のわけ。結論や終わり方と同じ名前は、どちらの行き先か決まらないので分けられない
bool routable(const Action& action, const std::string& kind) {
	return action.failure(kind) != nullptr && action.outcome(kind) == nullptr && kind != "denied" && kind != "expired" && kind != "failed" && kind != "cancelled";
}

Checked<Binding> read_binding(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"input", "ref", "const", "text"});
	if (r.ok() && value.size() != 1) r.fail_here("input・ref・const・text のどれか 1 つ");
	Binding out;
	if (r.has("input")) out = {Binding::Source::input, r.name("input")};
	else if (r.has("ref")) out = {Binding::Source::ref, r.name("ref")};
	else if (r.has("text")) out = {Binding::Source::written, r.name("text")};
	else out = {Binding::Source::constant, r.id("const")};
	if (!r.ok()) return std::unexpected(*r.error());
	return out;
}

void read_bindings(ObjectReader& r, std::string_view key, std::map<std::string, Binding>& out) {
	const Json* map = r.optional_member(key);
	if (map == nullptr) return;
	if (!map->is_object()) return r.fail(key, "map が要る");
	for (const auto& item : map->items()) {
		if (!is_name(item.key())) return r.fail(key, "名前の形が違う: " + item.key());
		auto binding = read_binding(item.value(), r.at(key) + "." + item.key());
		if (!binding) return r.adopt(binding.error());
		out.emplace(item.key(), std::move(*binding));
	}
}

Checked<DecisionSpec> read_decision(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"role", "command", "reason", "expiresMs"});
	DecisionSpec out;
	out.role = r.name("role");
	out.command = r.text("command");
	out.reason = r.text("reason");
	//判断の期限は 1 日より長くてよい (最長 90 日)
	out.expires_ms = r.integer("expiresMs", 1, 90 * kMaxDurationMs);
	if (!r.ok()) return std::unexpected(*r.error());
	return out;
}

//{名前: {type, required, values?, of?, from}}
void read_outputs(ObjectReader& r, const Json& value, std::map<std::string, OutputSpec>& out) {
	if (!value.is_object()) return r.fail("outputs", "map が要る");
	Json fields = value;
	std::map<std::string, Binding> from;
	for (const auto& item : value.items()) {
		const auto at = r.at("outputs") + "." + item.key();
		if (!item.value().is_object() || !item.value().contains("from")) return r.fail("outputs", "from が要る: " + item.key());
		auto binding = read_binding(item.value().at("from"), at + ".from");
		if (!binding) return r.adopt(binding.error());
		from.emplace(item.key(), std::move(*binding));
		fields[item.key()].erase("from");
	}
	auto typed = parse_fields(fields, r.at("outputs"));
	if (!typed) return r.adopt(typed.error());
	for (auto& [name, field] : *typed) out.emplace(name, OutputSpec{std::move(field), std::move(from.at(name))});
}

Checked<FlowState> read_state(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"id", "summary", "ask", "version", "with", "decision", "result", "expect", "retry", "repoll", "fallback", "maxVisits", "stalledAfterMs", "end"});
	FlowState out;
	out.id = r.name("id");
	out.summary = r.text("summary");
	if (r.has("end")) {
		const auto end = parse_run_status(r.one_of("end", {"completed", "failed", "cancelled", "timed_out"}));
		out.end = end;
		for (const char* key : {"ask", "version", "with", "decision", "result", "expect", "retry", "repoll", "fallback", "maxVisits", "stalledAfterMs"}) {
			if (r.has(key)) r.fail(key, "終端の状態には書けない");
		}
		if (!r.ok()) return std::unexpected(*r.error());
		return out;
	}
	if (r.has("ask")) out.ask = r.subject("ask");
	if (r.has("version")) {
		out.version = r.text("version");
		if (r.ok() && !parse_version(*out.version)) r.fail("version", "主題の版 (1.0.0 の形) が要る");
	}
	read_bindings(r, "with", out.with);
	read_bindings(r, "expect", out.expect);
	if (const Json* decision = r.optional_member("decision")) {
		auto parsed = read_decision(*decision, r.at("decision"));
		if (parsed) out.decision = std::move(*parsed);
		else r.adopt(parsed.error());
	}
	if (const Json* result = r.member("result")) {
		if (!result->is_object() || result->empty()) r.fail("result", "行き先の map が要る");
		else {
			for (const auto& item : result->items()) {
				if (!result_key(item.key()) || !item.value().is_string() || !is_name(item.value().get_ref<const std::string&>())) {
					r.fail("result", "結論か終端種別 → 状態 id だけ: " + item.key());
					break;
				}
				out.result.emplace(item.key(), item.value().get<std::string>());
			}
		}
	}
	if (const Json* retry = r.optional_member("retry")) {
		ObjectReader t(*retry, r.at("retry"), {"maxAttempts", "backoffMs"});
		out.retry = RetrySpec{t.integer("maxAttempts", 1, 8), t.integer("backoffMs", 1, kMaxDurationMs)};
		if (!t.ok()) r.adopt(*t.error());
	}
	if (const Json* repoll = r.optional_member("repoll")) {
		ObjectReader t(*repoll, r.at("repoll"), {"on", "everyMs", "maxRounds", "exceeded", "reason"});
		RepollSpec spec;
		if (const Json* on = t.array("on", 1, 64)) {
			for (const auto& item : *on) {
				if (item.is_string() && is_name(item.get_ref<const std::string&>())) spec.on.push_back(item.get<std::string>());
				else t.fail("on", "結論の名前だけ");
			}
		}
		spec.every_ms = t.integer("everyMs", 1, kMaxDurationMs);
		spec.max_rounds = t.integer("maxRounds", 1, 100000);
		spec.exceeded_blocks = t.one_of("exceeded", {"blocked", "waiting-person"}) == "blocked";
		spec.reason = t.name("reason");
		if (!t.ok()) r.adopt(*t.error());
		out.repoll = std::move(spec);
	}
	if (const Json* fallback = r.optional_member("fallback")) {
		ObjectReader t(*fallback, r.at("fallback"), {"maxProbes", "backoffMs", "budgetMs", "readSubject", "displayMaxAgeMs"});
		out.fallback.max_probes = t.integer("maxProbes", 1, 64);
		out.fallback.backoff_ms = t.integer("backoffMs", 1, kMaxDurationMs);
		out.fallback.budget_ms = t.integer("budgetMs", 1, kMaxDurationMs);
		if (t.has("readSubject")) out.fallback.read_subject = t.subject("readSubject");
		out.fallback.display_max_age_ms = t.optional_integer("displayMaxAgeMs", 1, kMaxDurationMs);
		if (!t.ok()) r.adopt(*t.error());
	}
	out.max_visits = r.optional_integer("maxVisits", 1, 1000).value_or(1);
	out.stalled_after_ms = r.optional_integer("stalledAfterMs", 1, kMaxDurationMs).value_or(out.stalled_after_ms);
	if (r.ok()) {
		if (!out.ask && !out.decision) r.fail_here("ask・decision・end のどれかが要る");
		if (!out.ask && (!out.with.empty() || !out.expect.empty() || out.retry || out.repoll || out.version || r.has("fallback"))) r.fail_here("人の判断だけの状態に version・with・expect・retry・repoll・fallback は書けない");
	}
	if (!r.ok()) return std::unexpected(*r.error());
	return out;
}

//ある状態に入ったときに必ず揃っている参照とその型
using Available = std::map<std::string, Field>;

bool same_type(const Field& give, const Field& need) {
	if (give.type != need.type) {
		//positive は uint に入る
		return give.type == FieldType::positive && need.type == FieldType::uint_;
	}
	if (give.type == FieldType::entity) return give.of == need.of;
	if (give.type == FieldType::enumeration) {
		return std::ranges::all_of(give.values, [&need](const std::string& v) { return std::ranges::find(need.values, v) != need.values.end(); });
	}
	return true;
}

Json fields_shape(const Action& action, const char* what) {
	//代替の読取が同じ入力・同じ結論を返すかを比べるための形
	Json out = Json::object();
	const auto put = [](Json& target, const Fields& fields) {
		for (const auto& [name, field] : fields) {
			Json f = {{"type", std::string(name_of(field.type))}, {"required", field.required}, {"values", field.values}};
			if (field.of) f["of"] = *field.of;
			target[name] = std::move(f);
		}
	};
	if (std::string_view(what) == "needs") put(out, action.needs);
	else {
		for (const auto& outcome : action.outcomes) {
			out[outcome.name] = Json::object();
			put(out[outcome.name], outcome.gives);
		}
	}
	return out;
}

} // namespace

const FlowState* FlowDefinition::state(std::string_view id) const {
	const auto found = std::ranges::find(states, id, &FlowState::id);
	return found == states.end() ? nullptr : &*found;
}

namespace {

//文は渡す先の Claude などが読む物。ここでは、読める文字だけで、大きすぎないことだけを見る
bool is_written(const Json& value) {
	if (!value.is_string()) return false;
	const auto& text = value.get_ref<const std::string&>();
	return !text.empty() && text.size() <= kMaxWrittenBytes && is_utf8(text) &&
		std::ranges::none_of(text, [](char c) { return (static_cast<unsigned char>(c) < 0x20 && c != '\n' && c != '\t') || c == 0x7f; });
}

//段の written を、文の名前から SHA-256 に替える。どの段も使わない文は、書き間違いとして断る
void settle_texts(ObjectReader& r, const Json& texts, FlowDefinition& out) {
	if (!texts.is_object()) return r.fail("texts", "名前 → 文 の map が要る");
	std::map<std::string, std::string> hashes;
	std::size_t total = 0;
	for (const auto& [name, text] : texts.items()) {
		if (!is_name(name) || !is_written(text)) return r.fail("texts", "1 つ 16 KiB までの文だけ: " + name);
		total += text.get_ref<const std::string&>().size();
		const auto hash = lapilli::crypto::sha256_hex(text.get_ref<const std::string&>());
		out.texts.emplace(hash, text.get<std::string>());
		hashes.emplace(name, hash);
	}
	if (total > kMaxWrittenTotal) return r.fail("texts", "文は合わせて 32 KiB まで");
	std::set<std::string> used;
	for (auto& state : out.states) {
		for (auto& [name, binding] : state.with) {
			if (binding.source != Binding::Source::written) continue;
			const auto found = hashes.find(binding.name);
			if (found == hashes.end()) return r.fail("texts", "段 " + state.id + " の文が無い: " + binding.name);
			used.insert(binding.name);
			binding.name = found->second;
		}
	}
	for (const auto& [name, hash] : hashes) {
		if (!used.contains(name)) return r.fail("texts", "どの段も使っていない文: " + name);
	}
}
bool holds_text(const Fields& fields) {
	return std::ranges::any_of(fields, [](const auto& item) { return item.second.type == FieldType::text; });
}

} // namespace

Checked<FlowDefinition> parse_flow(const Json& value) {
	ObjectReader r(value, "flow", {"flow", "rev", "summary", "start", "inputs", "outputs", "texts", "initial", "states", "criteria", "publication"});
	FlowDefinition out;
	out.flow = r.name("flow");
	out.rev = r.integer("rev", 1, kMaxSafeInteger);
	out.summary = r.text("summary");
	if (const Json* start = r.member("start")) {
		ObjectReader s(*start, r.at("start"), {"by", "on", "once", "every"});
		if (const Json* by = s.array("by", 0, 2)) {
			for (const auto& item : *by) {
				if (item == "person") out.by_person = true;
				else if (item == "schedule") out.by_schedule = true;
				else s.fail("by", "person / schedule だけ");
			}
		}
		if (const Json* on = s.optional_member("on")) {
			if (!on->is_array()) s.fail("on", "主題の配列");
			else {
				for (const auto& item : *on) {
					if (item.is_string() && is_subject(item.get_ref<const std::string&>())) out.on.push_back(item.get<std::string>());
					else s.fail("on", "主題だけ");
				}
			}
		}
		if (const Json* every = s.optional_member("every")) {
			ObjectReader e(*every, s.at("every"), {"ms", "inputs"});
			EverySpec spec{e.integer("ms", kMinEveryMs, kMaxEveryMs), Json::object()};
			if (const Json* given = e.member("inputs")) spec.inputs = *given;
			if (!e.ok()) s.adopt(*e.error());
			else if (!out.by_schedule) s.fail("every", "by に schedule が要る");
			out.every = std::move(spec);
		}
		if (s.has("once")) out.once_per_entity = s.one_of("once", {"entity"}) == "entity";
		if (s.ok() && !out.by_person && !out.by_schedule && out.on.empty()) s.fail_here("始めるきっかけが無い");
		if (!s.ok()) r.adopt(*s.error());
	}
	if (const Json* inputs = r.member("inputs")) {
		auto fields = parse_fields(*inputs, r.at("inputs"));
		if (fields) out.inputs = std::move(*fields);
		else r.adopt(fields.error());
	}
	if (const Json* outputs = r.optional_member("outputs")) read_outputs(r, *outputs, out.outputs);
	out.initial = r.name("initial");
	if (const Json* states = r.array("states", 2, kMaxStates)) {
		std::size_t index = 0;
		for (const auto& item : *states) {
			auto state = read_state(item, index_path(r.at("states"), index++));
			if (!state) {
				r.adopt(state.error());
				break;
			}
			if (out.state(state->id) != nullptr) r.fail("states", "状態 id が重複: " + state->id);
			out.states.push_back(std::move(*state));
		}
	}
	const Json* texts = r.optional_member("texts");
	settle_texts(r, texts != nullptr ? *texts : Json::object(), out);
	if (holds_text(out.inputs)) r.fail("inputs", "文 (text) は、はじめの値にできない");
	for (const auto& [name, output] : out.outputs) {
		if (output.field.type == FieldType::text) r.fail("outputs", "文 (text) は返せない: " + name);
	}
	if (const Json* criteria = r.array("criteria", 0, 64)) {
		std::size_t index = 0;
		for (const auto& item : *criteria) {
			ObjectReader c(item, index_path(r.at("criteria"), index++), {"id", "state", "outcome"});
			CriterionBinding binding{c.id("id"), c.name("state"), c.name("outcome")};
			if (!c.ok()) r.adopt(*c.error());
			out.criteria.push_back(std::move(binding));
		}
	}
	if (const Json* publication = r.optional_member("publication")) {
		ObjectReader p(*publication, r.at("publication"), {"change", "head", "pr"});
		PublicationSpec spec;
		for (const auto& [key, to] : {std::pair{"change", &spec.change}, {"head", &spec.head}, {"pr", &spec.pr}}) {
			const Json* value_of = p.member(key);
			if (value_of == nullptr) break;
			auto binding = read_binding(*value_of, p.at(key));
			if (binding) *to = std::move(*binding);
			else p.adopt(binding.error());
		}
		if (!p.ok()) r.adopt(*p.error());
		out.publication = std::move(spec);
	}
	if (!r.ok()) return std::unexpected(*r.error());
	auto digest = cbor::digest(value);
	if (!digest) return std::unexpected(digest.error());
	out.raw = value;
	out.digest = std::move(*digest);
	return out;
}

ApprovalNeed approval_need(const FlowState& state, const Action* action) {
	ApprovalNeed out;
	if (action != nullptr && action->auth.human_approval) out = {true, action->auth.role.value_or("")};
	if (state.decision) out = {true, state.decision->role};
	return out;
}

const std::string& after_failure(const FlowState& state, const Action& action, const std::string& kind) {
	const auto split = routable(action, kind) ? state.result.find(kind) : state.result.end();
	return split == state.result.end() ? state.result.at("failed") : split->second;
}

std::vector<ContractError> check_flow(const FlowDefinition& flow, const ActionResolver& resolve) {
	std::vector<ContractError> errors;
	const auto fail = [&errors](const std::string& path, std::string message) { errors.push_back({path, std::move(message)}); };
	if (flow.state(flow.initial) == nullptr) {
		fail("flow.initial", "states に無い");
		return errors;
	}
	std::map<std::string, const Action*> actions;
	for (const auto& state : flow.states) {
		if (!state.ask) continue;
		const std::string at = "flow." + state.id;
		const Action* action = resolve(*state.ask);
		if (action == nullptr) {
			fail(at + ".ask", "答える提供者が 1 つに決まらない: " + *state.ask);
			continue;
		}
		if (action->lifecycle.state != LifeState::active) fail(at + ".ask", "新しい run では使えない (廃止予定か廃止): " + *state.ask);
		if (state.version && *state.version != action->version.text()) fail(at + ".version", "部品の版が違う。定義は " + *state.version + "、つながっているのは " + action->version.text());
		actions[state.id] = action;
		for (const auto& [name, need] : action->needs) {
			if (need.required && !state.with.contains(name)) fail(at + ".with", "必須の入力が無い: " + name);
		}
		for (const auto& [name, binding] : state.with) {
			if (!action->needs.contains(name)) fail(at + ".with", "宣言に無い入力: " + name);
		}
		if (action->auth.human_approval && state.decision && state.decision->role != action->auth.role) {
			fail(at + ".decision.role", "宣言が求める役割 " + action->auth.role.value_or("") + " と違う");
		}
		if (action->auth.human_approval && !state.decision) fail(at + ".decision", "人の許可が要る主題には、人に出す操作と理由と期限が要る");
		if (state.retry && state.retry->max_attempts > action->exec.max_attempts) fail(at + ".retry", "宣言の maxAttempts を超える");
		if (state.repoll) {
			if (action->exec.write) fail(at + ".repoll", "読取だけに使える");
			for (const auto& name : state.repoll->on) {
				if (action->outcome(name) == nullptr) fail(at + ".repoll.on", "宣言に無い結論: " + name);
			}
		}
		if (state.fallback.read_subject) {
			const Action* other = resolve(*state.fallback.read_subject);
			if (action->exec.write) fail(at + ".fallback.readSubject", "書込の代替は出せない (照会だけ)");
			else if (other == nullptr) fail(at + ".fallback.readSubject", "答える提供者が 1 つに決まらない");
			else if (other->exec.write || other->auth.human_approval) fail(at + ".fallback.readSubject", "許可の要らない読取だけ");
			else if (other->subject == action->subject || fields_shape(*other, "needs") != fields_shape(*action, "needs") ||
				fields_shape(*other, "outcomes") != fields_shape(*action, "outcomes")) {
				fail(at + ".fallback.readSubject", "元と同じ入力・同じ結論の別の主題でない");
			}
		}
	}
	for (const auto& state : flow.states) {
		if (state.end) continue;
		const std::string at = "flow." + state.id + ".result";
		std::set<std::string> expected;
		if (state.ask) {
			const auto found = actions.find(state.id);
			if (found == actions.end()) continue;
			for (const auto& outcome : found->second->outcomes) expected.insert(outcome.name);
			expected.insert({"failed", "cancelled", "timed_out"});
		} else {
			expected.insert("approved");
		}
		if (state.decision) expected.insert({"denied", "expired"});
		for (const auto& key : expected) {
			if (!state.result.contains(key)) fail(at, "行き先が無い: " + key);
		}
		for (const auto& [key, next] : state.result) {
			if (!expected.contains(key) && !(state.ask && routable(*actions.at(state.id), key))) fail(at, "起こらない結論: " + key);
			if (flow.state(next) == nullptr) fail(at, "状態が無い: " + next);
		}
	}
	for (const auto& criterion : flow.criteria) {
		const auto found = actions.find(criterion.state);
		const FlowState* state = flow.state(criterion.state);
		const bool person = state != nullptr && !state->ask && !state->end && criterion.outcome == "approved";
		const Outcome* outcome = found == actions.end() ? nullptr : found->second->outcome(criterion.outcome);
		if (!person && outcome == nullptr) fail("flow.criteria." + criterion.criterion, "結び付く工程の結論が無い");
		//読取の結論を完了条件にするなら、対象の版を指す値を必ず照合する。型が合うだけでは、別の版を読んでも通ってしまう
		if (outcome == nullptr || found->second->exec.write) continue;
		for (const auto& [name, field] : outcome->gives) {
			const bool version = field.type == FieldType::commit || field.type == FieldType::hash || field.type == FieldType::artifact;
			if (version && !state->expect.contains(name)) fail("flow." + criterion.state + ".expect", "完了条件に使う読取は、読んだ版を照合する: " + name);
		}
	}
	if (flow.every) {
		if (auto error = check_values(flow.inputs, flow.every->inputs, "flow.start.every.inputs")) errors.push_back(std::move(*error));
		if (flow.once_per_entity) fail("flow.start.every", "対象 (entity) を決められないので、周期では始められない");
	}
	if (!errors.empty()) return errors;

	//到達できる状態と、ループの上限。上限のない閉路は持てない (maxVisits は必ず有限なので、閉路の状態は 2 以上を明示する)
	std::map<std::string, std::set<std::string>> next;
	for (const auto& state : flow.states) {
		for (const auto& [key, to] : state.result) next[state.id].insert(to);
	}
	const auto closure = [&next](const std::string& from) {
		std::set<std::string> seen;
		std::vector<std::string> queue(next[from].begin(), next[from].end());
		while (!queue.empty()) {
			const auto id = queue.back();
			queue.pop_back();
			if (seen.insert(id).second) queue.insert(queue.end(), next[id].begin(), next[id].end());
		}
		return seen;
	};
	auto reachable = closure(flow.initial);
	reachable.insert(flow.initial);
	bool completes = false;
	for (const auto& state : flow.states) {
		if (!reachable.contains(state.id)) fail("flow." + state.id, "初期状態から到達できない");
		completes |= state.end == RunStatus::completed;
		if (state.end) continue;
		const auto from_here = closure(state.id);
		if (from_here.contains(state.id) && state.max_visits < 2) fail("flow." + state.id + ".maxVisits", "ループに入る状態は回数の上限 (2 以上) が要る");
		if (std::ranges::none_of(flow.states, [&from_here](const FlowState& s) { return s.end && from_here.contains(s.id); })) {
			fail("flow." + state.id, "終端に届かない");
		}
	}
	if (!completes) fail("flow.states", "completed の終端が無い");
	if (!errors.empty()) return errors;

	//各状態の入り口で必ず揃う参照を、入る辺の共通部分として求める (任意の出力から必須の入力へは繋げない)
	std::map<std::string, std::optional<Available>> entry;
	entry[flow.initial] = Available{};
	for (bool changed = true; changed;) {
		changed = false;
		for (const auto& state : flow.states) {
			const auto here = entry.find(state.id);
			if (state.end || here == entry.end() || !here->second) continue;
			for (const auto& [key, to] : state.result) {
				Available out = *here->second;
				if (state.ask) {
					if (const Outcome* outcome = actions[state.id]->outcome(key)) {
						for (const auto& [name, field] : outcome->gives) {
							if (field.required) out[name] = field;
							else out.erase(name);	//上書きされたかが決まらない
						}
					}
				}
				auto& target = entry[to];
				if (!target) {
					target = std::move(out);
					changed = true;
					continue;
				}
				for (auto it = target->begin(); it != target->end();) {
					const auto same = out.find(it->first);
					if (same == out.end() || !same_type(same->second, it->second) || !same_type(it->second, same->second)) {
						it = target->erase(it);
						changed = true;
					} else {
						++it;
					}
				}
			}
		}
	}
	//省ける値を、前のどれかの工程が渡すかもしれないか。渡さなかった時は、欠けたまま頼む
	const auto may_be_given = [&](const std::string& name, const Field& need, const std::string& state) {
		return std::ranges::any_of(flow.states, [&](const FlowState& before) {
			const auto action = actions.find(before.id);
			return action != actions.end() && std::ranges::any_of(action->second->outcomes, [&](const Outcome& outcome) {
				const auto field = outcome.gives.find(name);
				if (field == outcome.gives.end() || !same_type(field->second, need)) return false;
				const auto& to = before.result.at(outcome.name);
				return to == state || closure(to).contains(state);
			});
		});
	};
	const auto check_binding = [&](const std::string& at, const std::string& name, const Binding& binding, const Field& need, const std::string& state) {
		if ((binding.source == Binding::Source::written) != (need.type == FieldType::text)) return fail(at, need.type == FieldType::text ? "定義に書いた文だけを渡せる" : "文を受け取る値ではない");
		if (binding.source == Binding::Source::written) return;
		if (binding.source == Binding::Source::constant) {
			const Json one = {{name, binding.name}};
			if (need.type != FieldType::id && need.type != FieldType::enumeration) fail(at, "定数は id と enum だけ");
			else if (check_values(Fields{{name, need}}, one, at)) fail(at, "定数が型に合わない");
			return;
		}
		const Field* give = nullptr;
		if (binding.source == Binding::Source::input) {
			const auto found = flow.inputs.find(binding.name);
			if (found != flow.inputs.end()) give = &found->second;
		} else if (const auto& available = entry[state]) {
			const auto found = available->find(binding.name);
			if (found != available->end()) give = &found->second;
			else if (!need.required && may_be_given(binding.name, need, state)) return;
		}
		if (give == nullptr) fail(at, "ここまでに必ず揃うとは限らない: " + binding.name);
		else if (!same_type(*give, need)) fail(at, "型が合わない");
		else if (need.required && !give->required) fail(at, "省略できる値を必須の入力に繋いでいる");
	};
	const auto given_somewhere = [&](const std::string& name, const Field& need) {
		return std::ranges::any_of(actions, [&](const auto& item) {
			return std::ranges::any_of(item.second->outcomes, [&](const Outcome& outcome) {
				const auto found = outcome.gives.find(name);
				return found != outcome.gives.end() && same_type(found->second, need);
			});
		});
	};
	for (const auto& state : flow.states) {
		if (state.end == RunStatus::completed) {
			for (const auto& [name, output] : flow.outputs) {
				if (!output.field.required && output.from.source == Binding::Source::ref && given_somewhere(output.from.name, output.field)) continue;
				check_binding("flow.outputs." + name, name, output.from, output.field, state.id);
			}
		}
		if (flow.publication && state.end == RunStatus::completed) {
			const Field id{FieldType::id, true, {}, {}};
			const Field commit{FieldType::commit, true, {}, {}};
			check_binding("flow.publication.change", "change", flow.publication->change, id, state.id);
			check_binding("flow.publication.head", "head", flow.publication->head, commit, state.id);
			check_binding("flow.publication.pr", "pr", flow.publication->pr, id, state.id);
		}
		if (!state.ask) continue;
		const Action* action = actions[state.id];
		for (const auto& [name, binding] : state.with) check_binding("flow." + state.id + ".with." + name, name, binding, action->needs.at(name), state.id);
		for (const auto& [name, binding] : state.expect) {
			const auto at = "flow." + state.id + ".expect." + name;
			bool given = false;
			for (const auto& outcome : action->outcomes) {
				const auto field = outcome.gives.find(name);
				if (field == outcome.gives.end()) continue;
				given = true;
				check_binding(at, name, binding, field->second, state.id);
			}
			if (!given) fail(at, "宣言に無い出力");
		}
	}
	return errors;
}

} // namespace concordia::ana
