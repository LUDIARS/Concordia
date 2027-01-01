// Domain: ana-engine
#include "ana/contract/catalog.hpp"

#include "ana/contract/cbor.hpp"

#include <algorithm>
#include <concepts>
#include <functional>
#include <set>

namespace concordia::ana {

namespace {

constexpr std::pair<FieldType, std::string_view> kFieldTypes[] = {{FieldType::id, "id"}, {FieldType::commit, "commit"}, {FieldType::hash, "hash"},
	{FieldType::uint_, "uint"}, {FieldType::positive, "positive"}, {FieldType::boolean, "bool"}, {FieldType::time, "time"},
	{FieldType::enumeration, "enum"}, {FieldType::entity, "entity"}, {FieldType::artifact, "artifact"}, {FieldType::text, "text"}};

constexpr std::size_t kMaxList = 64;
constexpr std::size_t kMaxFields = 32;

template <class T>
Checked<T> failed(ObjectReader& reader) {
	return std::unexpected(*reader.error());
}

//文字列の配列。集合は ASCII 昇順・重複なし、順序に意味があるものは重複だけを見る
std::vector<std::string> read_names(ObjectReader& reader, std::string_view key, std::size_t min, bool (*valid)(std::string_view), bool sorted_set) {
	std::vector<std::string> out;
	const Json* list = reader.array(key, min, kMaxList);
	if (list == nullptr) return out;
	for (const auto& item : *list) {
		if (!item.is_string() || !valid(item.get_ref<const std::string&>())) {
			reader.fail(key, "要素の形が違う");
			return {};
		}
		out.push_back(item.get<std::string>());
	}
	if (std::set<std::string>(out.begin(), out.end()).size() != out.size()) reader.fail(key, "重複がある");
	if (sorted_set && !std::ranges::is_sorted(out)) reader.fail(key, "ASCII の昇順でない");
	return out;
}

bool contains(const std::vector<std::string>& list, std::string_view value) { return std::ranges::find(list, value) != list.end(); }

template <class T, std::invocable<const Json&, const std::string&> F>
std::vector<T> read_list(ObjectReader& reader, std::string_view key, std::size_t min, F read) {
	std::vector<T> out;
	const Json* list = reader.array(key, min, kMaxList);
	if (list == nullptr) return out;
	std::size_t index = 0;
	for (const auto& item : *list) {
		auto parsed = read(item, index_path(reader.at(key), index++));
		if (!parsed) {
			reader.adopt(parsed.error());
			return {};
		}
		out.push_back(std::move(*parsed));
	}
	return out;
}

template <class T, class P>
void require_sorted_unique(ObjectReader& reader, std::string_view key, const std::vector<T>& list, P projection) {
	for (std::size_t i = 1; i < list.size(); ++i) {
		const auto& before = std::invoke(projection, list[i - 1]);
		const auto& after = std::invoke(projection, list[i]);
		if (before == after) reader.fail(key, "重複がある: " + after);
		else if (after < before) reader.fail(key, "一意キーの ASCII 昇順でない: " + after);
	}
}

Checked<Outcome> read_outcome(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"name", "gives", "touches"});
	Outcome out;
	out.name = r.name("name");
	if (const Json* gives = r.member("gives")) {
		auto fields = parse_fields(*gives, r.at("gives"));
		if (fields) out.gives = std::move(*fields);
		else r.adopt(fields.error());
		//文は、受け取る側だけの型。結論として返せると、外から来た文がそのまま次の頼みになる
		if (std::ranges::any_of(out.gives, [](const auto& item) { return item.second.type == FieldType::text; })) r.fail("gives", "text は返せない");
	}
	out.touches = read_list<Touch>(r, "touches", 0, [](const Json& item, const std::string& at) -> Checked<Touch> {
		ObjectReader t(item, at, {"of", "state"});
		Touch touch{t.name("of"), t.name("state")};
		if (!t.ok()) return failed<Touch>(t);
		return touch;
	});
	//結論の名前は失敗・取消・期限切れの遷移名と重ねない
	if (out.name == "failed" || out.name == "cancelled" || out.name == "timed-out" || out.name == "denied" || out.name == "expired") {
		r.fail("name", "終端の種別と同じ名前は使えない");
	}
	if (!r.ok()) return failed<Outcome>(r);
	return out;
}

Checked<Failure> read_failure(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"name", "retryable", "effect", "recovery"});
	Failure out;
	out.name = r.name("name");
	out.retryable = r.boolean("retryable");
	out.effect = parse_effect(r.one_of("effect", {"none", "committed", "partial", "unknown"})).value_or(Effect::unknown);
	const auto recovery = r.one_of("recovery", {"correct", "retry", "reconcile", "manual"});
	out.recovery = recovery == "correct" ? Recovery::correct : recovery == "retry" ? Recovery::retry : recovery == "reconcile" ? Recovery::reconcile : Recovery::manual;
	if (r.ok() && out.retryable && (out.effect != Effect::none || out.recovery != Recovery::retry)) {
		r.fail("retryable", "true は effect=none かつ recovery=retry のときだけ");
	}
	if (!r.ok()) return failed<Failure>(r);
	return out;
}

Checked<Exec> read_exec(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"mode", "effect", "dedupe", "cancel", "waitMs", "timeoutMs", "heartbeatMs", "retainMs", "maxAttempts", "via", "report"});
	Exec out;
	out.job = r.one_of("mode", {"reply", "job"}) == "job";
	out.write = r.one_of("effect", {"read", "write"}) == "write";
	r.one_of("dedupe", {"durable"});
	out.cooperative_cancel = r.one_of("cancel", {"none", "cooperative"}) == "cooperative";
	out.wait_ms = r.integer("waitMs", 1, kMaxDurationMs);
	out.timeout_ms = r.integer("timeoutMs", 1, kMaxDurationMs);
	out.heartbeat_ms = r.optional_integer("heartbeatMs", 1, kMaxDurationMs);
	out.retain_ms = r.integer("retainMs", 1, kMaxSafeInteger);
	out.max_attempts = r.integer("maxAttempts", 1, 8);
	out.launch = r.one_of("via", {"relay", "launch"}) == "launch";
	out.excubitor_report = r.one_of("report", {"self", "excubitor"}) == "excubitor";
	if (r.ok()) {
		if (out.wait_ms > out.timeout_ms) r.fail("waitMs", "timeoutMs 以下");
		if (out.job != out.heartbeat_ms.has_value()) r.fail("heartbeatMs", "job のときだけ必須");
		if (out.heartbeat_ms && *out.heartbeat_ms >= out.timeout_ms) r.fail("heartbeatMs", "timeoutMs 未満");
		if (!out.launch && out.excubitor_report) r.fail("report", "via=relay は report=self だけ");
		if (out.launch && !out.job) r.fail("via", "launch は job だけ");
	}
	if (!r.ok()) return failed<Exec>(r);
	return out;
}

Checked<Auth> read_auth(const Json& value, const std::string& path, const Fields& needs) {
	ObjectReader r(value, path, {"actor", "scopes", "resource", "approval", "role"});
	Auth out;
	out.person = r.one_of("actor", {"service", "person"}) == "person";
	out.scopes = read_names(r, "scopes", 1, is_subject, true);
	out.resource = read_names(r, "resource", 1, is_name, false);
	out.human_approval = r.one_of("approval", {"none", "human"}) == "human";
	out.role = r.optional_name("role");
	if (r.ok()) {
		if (out.human_approval != out.role.has_value()) r.fail("role", "approval=human のときだけ必須");
		for (const auto& name : out.resource) {
			const auto need = needs.find(name);
			if (name != "project" && (need == needs.end() || !need->second.required)) r.fail("resource", "project か必須の入力だけ: " + name);
		}
	}
	if (!r.ok()) return failed<Auth>(r);
	return out;
}

Checked<Lifecycle> read_lifecycle(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"state", "sunset"});
	Lifecycle out;
	const auto state = r.one_of("state", {"active", "deprecated", "withdrawn"});
	out.state = state == "active" ? LifeState::active : state == "deprecated" ? LifeState::deprecated : LifeState::withdrawn;
	if (const auto sunset = r.optional_time("sunset")) out.sunset_ms = parse_time(*sunset);
	if (r.ok()) {
		if (out.state == LifeState::active && out.sunset_ms) r.fail("sunset", "active では禁止");
		if (out.state == LifeState::deprecated && !out.sunset_ms) r.fail("sunset", "deprecated では必須");
	}
	if (!r.ok()) return failed<Lifecycle>(r);
	return out;
}

Checked<Action> read_action(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"subject", "version", "summary", "needs", "outcomes", "errors", "events", "exec", "auth", "lifecycle"});
	Action out;
	out.subject = r.subject("subject");
	out.version = r.version("version");
	out.summary = r.text("summary");
	if (const Json* needs = r.member("needs")) {
		auto fields = parse_fields(*needs, r.at("needs"));
		if (fields) out.needs = std::move(*fields);
		else r.adopt(fields.error());
	}
	out.outcomes = read_list<Outcome>(r, "outcomes", 1, read_outcome);
	out.errors = read_list<Failure>(r, "errors", 0, read_failure);
	require_sorted_unique(r, "outcomes", out.outcomes, &Outcome::name);
	require_sorted_unique(r, "errors", out.errors, &Failure::name);
	out.events = read_names(r, "events", 0, is_subject, true);
	const auto part = [&r](std::string_view key, auto read, auto& target) {
		const Json* member = r.member(key);
		if (member == nullptr) return;
		auto parsed = read(*member, r.at(key));
		if (parsed) target = std::move(*parsed);
		else r.adopt(parsed.error());
	};
	part("exec", read_exec, out.exec);
	part("auth", [&out](const Json& item, const std::string& at) { return read_auth(item, at, out.needs); }, out.auth);
	part("lifecycle", read_lifecycle, out.lifecycle);
	if (!r.ok()) return failed<Action>(r);
	return out;
}

Checked<EventDecl> read_event(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"subject", "fields", "of"});
	EventDecl out;
	out.subject = r.subject("subject");
	if (const Json* member = r.member("fields")) {
		auto fields = parse_fields(*member, r.at("fields"));
		if (fields) out.fields = std::move(*fields);
		else r.adopt(fields.error());
	}
	out.of = r.optional_name("of");
	if (!r.ok()) return failed<EventDecl>(r);
	return out;
}

Checked<Machine> read_machine(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"of", "states", "initial", "terminal", "transitions"});
	Machine out;
	out.of = r.name("of");
	out.states = read_names(r, "states", 1, is_name, true);
	out.initial = r.name("initial");
	out.terminal = read_names(r, "terminal", 0, is_name, true);
	out.transitions = read_list<Transition>(r, "transitions", 0, [](const Json& item, const std::string& at) -> Checked<Transition> {
		ObjectReader t(item, at, {"from", "on", "to"});
		Transition transition{t.name("from"), t.subject("on"), t.name("to")};
		if (!t.ok()) return failed<Transition>(t);
		return transition;
	});
	if (r.ok()) {
		if (!contains(out.states, out.initial)) r.fail("initial", "states に無い");
		for (const auto& name : out.terminal) {
			if (!contains(out.states, name)) r.fail("terminal", "states に無い: " + name);
		}
		std::set<std::pair<std::string, std::string>> edges;
		for (const auto& edge : out.transitions) {
			if (!contains(out.states, edge.from) || !contains(out.states, edge.to)) r.fail("transitions", "states に無い状態");
			if (contains(out.terminal, edge.from)) r.fail("transitions", "終端からの辺: " + edge.from);
			if (!edges.emplace(edge.from, edge.on).second) r.fail("transitions", "(from, on) が重複: " + edge.from + " / " + edge.on);
		}
		//到達できない状態を残さない
		std::set<std::string> reached{out.initial};
		for (bool grew = true; grew;) {
			grew = false;
			for (const auto& edge : out.transitions) grew |= reached.contains(edge.from) && reached.insert(edge.to).second;
		}
		for (const auto& state : out.states) {
			if (!reached.contains(state)) r.fail("states", "初期状態から到達できない: " + state);
		}
	}
	if (!r.ok()) return failed<Machine>(r);
	return out;
}

//Fields の entity の of が machines にあるか
void check_entities(ObjectReader& reader, const Catalog& catalog, const Fields& fields, const std::string& where) {
	for (const auto& [name, field] : fields) {
		if (field.of && catalog.machine(*field.of) == nullptr) reader.fail("machines", where + " の " + name + " が指す " + *field.of + " が無い");
	}
}

} // namespace

std::string_view name_of(FieldType value) {
	for (const auto& [type, name] : kFieldTypes) {
		if (type == value) return name;
	}
	return "?";
}

bool is_service_code(std::string_view text) { return is_id(text); }

const Outcome* Action::outcome(std::string_view name) const {
	const auto found = std::ranges::find(outcomes, name, &Outcome::name);
	return found == outcomes.end() ? nullptr : &*found;
}
const Failure* Action::failure(std::string_view name) const {
	const auto found = std::ranges::find(errors, name, &Failure::name);
	return found == errors.end() ? nullptr : &*found;
}
const Action* Catalog::action(std::string_view subject) const {
	const auto found = std::ranges::find(answers, subject, &Action::subject);
	return found == answers.end() ? nullptr : &*found;
}
const EventDecl* Catalog::event(std::string_view subject) const {
	const auto found = std::ranges::find(tells, subject, &EventDecl::subject);
	return found == tells.end() ? nullptr : &*found;
}
const Machine* Catalog::machine(std::string_view of) const {
	const auto found = std::ranges::find(machines, of, &Machine::of);
	return found == machines.end() ? nullptr : &*found;
}

Checked<Fields> parse_fields(const Json& value, const std::string& path) {
	if (!value.is_object()) return std::unexpected(ContractError{path, "map が要る"});
	if (value.size() > kMaxFields) return std::unexpected(ContractError{path, "32 件まで"});
	Fields out;
	for (const auto& item : value.items()) {
		const std::string at = path + "." + item.key();
		if (!is_name(item.key())) return std::unexpected(ContractError{at, "Name の形でない"});
		ObjectReader r(item.value(), at, {"type", "required", "values", "of"});
		Field field;
		const auto type = r.one_of("type", {"id", "commit", "hash", "uint", "positive", "bool", "time", "enum", "entity", "artifact", "text"});
		for (const auto& [known, name] : kFieldTypes) {
			if (name == type) field.type = known;
		}
		field.required = r.boolean("required");
		if (r.has("values")) field.values = read_names(r, "values", 1, is_name, true);
		field.of = r.optional_name("of");
		if (r.ok()) {
			if ((field.type == FieldType::enumeration) != !field.values.empty()) r.fail("values", "enum のときだけ必須");
			if ((field.type == FieldType::entity) != field.of.has_value()) r.fail("of", "entity のときだけ必須");
		}
		if (!r.ok()) return std::unexpected(*r.error());
		out.emplace(item.key(), std::move(field));
	}
	return out;
}

std::optional<ContractError> check_values(const Fields& fields, const Json& values, const std::string& path) {
	if (!values.is_object()) return ContractError{path, "map が要る"};
	for (const auto& item : values.items()) {
		if (!fields.contains(item.key())) return ContractError{path + "." + item.key(), "宣言に無い値"};
	}
	for (const auto& [name, field] : fields) {
		const std::string at = path + "." + name;
		const auto found = values.find(name);
		if (found == values.end()) {
			if (field.required) return ContractError{at, "必須の値が無い"};
			continue;
		}
		const Json& value = *found;
		const auto text = [&value](bool (*valid)(std::string_view)) { return value.is_string() && valid(value.get_ref<const std::string&>()); };
		bool ok = false;
		switch (field.type) {
		case FieldType::id: ok = text(is_id); break;
		case FieldType::commit: ok = text(is_commit); break;
		case FieldType::hash:
		case FieldType::text: ok = text(is_hash); break;
		case FieldType::time: ok = text([](std::string_view t) { return parse_time(t).has_value(); }); break;
		case FieldType::boolean: ok = value.is_boolean(); break;
		case FieldType::uint_:
		case FieldType::positive:
			ok = value.is_number_integer() && !(value.is_number_unsigned() && value.get<std::uint64_t>() > static_cast<std::uint64_t>(kMaxSafeInteger)) &&
				value.get<std::int64_t>() >= (field.type == FieldType::positive ? 1 : 0) && value.get<std::int64_t>() <= kMaxSafeInteger;
			break;
		case FieldType::enumeration: ok = value.is_string() && contains(field.values, value.get_ref<const std::string&>()); break;
		case FieldType::entity: {
			ObjectReader r(value, at, {"of", "entity", "revision"});
			const auto of = r.name("of");
			r.id("entity");
			r.integer("revision", 1, kMaxSafeInteger);
			if (!r.ok()) return *r.error();
			ok = field.of == of;
			break;
		}
		case FieldType::artifact: {
			ObjectReader r(value, at, {"store", "object", "generation", "project", "variant", "build", "commit", "sha256", "sizeBytes", "platform", "delivery"});
			r.name("store");
			for (const char* key : {"object", "generation", "project", "variant", "build"}) r.id(key);
			r.commit("commit");
			r.hash("sha256");
			r.integer("sizeBytes", 0, kMaxSafeInteger);
			r.name("platform");
			r.one_of("delivery", {"download", "deployable"});
			if (!r.ok()) return *r.error();
			ok = true;
			break;
		}
		}
		if (!ok) return ContractError{at, std::string(name_of(field.type)) + " の値でない"};
	}
	return std::nullopt;
}

Checked<Catalog> parse_catalog(const Json& value) {
	ObjectReader r(value, "catalog", {"schema", "service", "revision", "summary", "answers", "asks", "tells", "hears", "machines", "extensions"});
	Catalog out;
	out.schema = r.version("schema");
	if (r.ok() && out.schema.major != 1) r.fail("schema", "対応していない文法の版");
	out.service = r.id("service");
	out.revision = r.integer("revision", 1, kMaxSafeInteger);
	out.summary = r.text("summary");
	out.answers = read_list<Action>(r, "answers", 0, read_action);
	require_sorted_unique(r, "answers", out.answers, &Action::subject);
	out.asks = read_names(r, "asks", 0, is_subject, true);
	out.tells = read_list<EventDecl>(r, "tells", 0, read_event);
	require_sorted_unique(r, "tells", out.tells, &EventDecl::subject);
	out.hears = read_names(r, "hears", 0, is_subject, true);
	out.machines = read_list<Machine>(r, "machines", 0, read_machine);
	require_sorted_unique(r, "machines", out.machines, &Machine::of);
	if (const Json* extensions = r.optional_member("extensions")) {
		//動作に効かない注記だけ (主題 → 文)
		if (!extensions->is_object() || extensions->size() > 16) r.fail("extensions", "16 項目までの map");
		else {
			for (const auto& item : extensions->items()) {
				if (!is_subject(item.key()) || !item.value().is_string() || !is_text(item.value().get_ref<const std::string&>())) r.fail("extensions", "Subject → Text だけ");
			}
		}
	}
	if (r.ok()) {
		for (const auto& action : out.answers) {
			check_entities(r, out, action.needs, action.subject);
			for (const auto& event : action.events) {
				if (out.event(event) == nullptr) r.fail("tells", action.subject + " の events " + event + " が無い");
			}
			for (const auto& outcome : action.outcomes) {
				check_entities(r, out, outcome.gives, action.subject + "/" + outcome.name);
				for (const auto& touch : outcome.touches) {
					const Machine* machine = out.machine(touch.of);
					if (machine == nullptr || !contains(machine->states, touch.state)) r.fail("machines", outcome.name + " の touches が状態表に無い");
				}
			}
		}
		for (const auto& event : out.tells) {
			check_entities(r, out, event.fields, event.subject);
			if (event.of && out.machine(*event.of) == nullptr) r.fail("machines", event.subject + " の of が無い");
		}
		for (const auto& machine : out.machines) {
			for (const auto& edge : machine.transitions) {
				const EventDecl* event = out.event(edge.on);
				if (event == nullptr) r.fail("tells", machine.of + " の遷移 " + edge.on + " が無い");
				else if (event->of != machine.of) r.fail("tells", edge.on + " の of が " + machine.of + " でない");
			}
		}
	}
	if (!r.ok()) return std::unexpected(*r.error());
	auto rev = cbor::digest(value);
	if (!rev) return std::unexpected(rev.error());
	out.raw = value;
	out.decl_rev = std::move(*rev);
	return out;
}

std::optional<ContractError> check_same_version_same_meaning(const Catalog& before, const Catalog& after) {
	const auto meaning = [](const Catalog& catalog, const std::string& subject) -> std::optional<Json> {
		for (const auto& item : catalog.raw["answers"]) {
			if (item["subject"] != subject) continue;
			Json copy = item;
			//表示と廃止の予定は意味に含めない
			copy.erase("summary");
			copy.erase("lifecycle");
			return copy;
		}
		return std::nullopt;
	};
	for (const auto& action : before.answers) {
		const Action* next = after.action(action.subject);
		if (next == nullptr || next->version != action.version) continue;
		const auto a = meaning(before, action.subject);
		const auto b = meaning(after, action.subject);
		if (cbor::encode(*a) != cbor::encode(*b)) {
			return ContractError{"answers." + action.subject, "同じ版 " + action.version.text() + " のまま意味が変わっている"};
		}
	}
	return std::nullopt;
}

} // namespace concordia::ana
