// Domain: ana-engine
#include "ana/ledger/records.hpp"

#include <concepts>
#include <stdexcept>
#include <type_traits>

namespace concordia::ana {

namespace {

//1 つの型につき項目の一覧を 1 回だけ書き、書き出しと読み戻しの両方に使う。
//既定値のままの空の文字列と nullopt は書かない (読み戻しで同じ値になる)
template <class T>
T parsed(Checked<T> value) {
	if (!value) throw std::runtime_error("ana ledger: broken record: " + value.error().text());
	return std::move(*value);
}
template <class T>
T named(std::optional<T> value, const Json& raw) {
	if (!value) throw std::runtime_error("ana ledger: unknown name: " + raw.dump());
	return *value;
}

Json encode(const std::string& v) { return v; }
Json encode(std::int64_t v) { return v; }
Json encode(bool v) { return v; }
Json encode(const Json& v) { return v; }
Json encode(const Pin& v) { return to_json(v); }
Json encode(const Snapshot& v) { return to_json(v); }
Json encode(const Result& v) { return to_json(v); }
Json encode(const TaskBasis& v) { return to_json(v); }
Json encode(const PublicationTarget& v) {
	return {{"targetId", v.target_id}, {"repoId", v.repo_id}, {"repo", v.repo}, {"remoteId", v.remote_id}, {"remoteRef", v.remote_ref}};
}
template <class E>
	requires std::is_enum_v<E>
Json encode(E v) {
	return std::string(name_of(v));
}
Json encode(const Step& v);
Json encode(const CancelIntent& v);
Json encode(const Conflict& v);
template <class T>
Json encode(const std::vector<T>& v) {
	Json out = Json::array();
	for (const auto& item : v) out.push_back(encode(item));
	return out;
}
template <class T>
Json encode(const std::map<std::string, T>& v) {
	Json out = Json::object();
	for (const auto& [key, item] : v) out[key] = encode(item);
	return out;
}

void decode(const Json& j, std::string& v) { v = j.get<std::string>(); }
void decode(const Json& j, std::int64_t& v) { v = j.get<std::int64_t>(); }
void decode(const Json& j, bool& v) { v = j.get<bool>(); }
void decode(const Json& j, Json& v) { v = j; }
void decode(const Json& j, Pin& v) { v = parsed(parse_pin(j, "pin")); }
void decode(const Json& j, Snapshot& v) { v = parsed(parse_snapshot(j, "snapshot")); }
void decode(const Json& j, Result& v) { v = parsed(parse_result(j, "result")); }
void decode(const Json& j, TaskBasis& v) { v = parsed(parse_task_basis(j, "basis")); }
void decode(const Json& j, PublicationTarget& v) {
	v = {j.at("targetId").get<std::string>(), j.at("repoId").get<std::string>(), j.at("repo").get<std::string>(), j.at("remoteId").get<std::string>(),
		j.at("remoteRef").get<std::string>()};
}
void decode(const Json& j, RunStatus& v) { v = named(parse_run_status(j.get<std::string>()), j); }
void decode(const Json& j, KickObservation& v) { v = named(parse_kick_observation(j.get<std::string>()), j); }
void decode(const Json& j, KickDisposition& v) { v = named(parse_kick_disposition(j.get<std::string>()), j); }
void decode(const Json& j, DecisionStatus& v) { v = named(parse_decision_status(j.get<std::string>()), j); }
void decode(const Json& j, DecisionChoice& v) { v = named(parse_decision_choice(j.get<std::string>()), j); }
void decode(const Json& j, Step& v);
void decode(const Json& j, CancelIntent& v);
void decode(const Json& j, Conflict& v);
template <class T>
void decode(const Json& j, std::vector<T>& v) {
	for (const auto& item : j) decode(item, v.emplace_back());
}
template <class T>
void decode(const Json& j, std::map<std::string, T>& v) {
	for (const auto& item : j.items()) decode(item.value(), v[item.key()]);
}

struct Writer {
	Json out = Json::object();
	template <class T>
	void operator()(const char* key, const T& value) {
		if constexpr (std::same_as<T, std::string>) {
			if (value.empty()) return;
		}
		out[key] = encode(value);
	}
	template <class T>
	void operator()(const char* key, const std::optional<T>& value) {
		if (value) out[key] = encode(*value);
	}
};
struct Loader {
	const Json& in;
	template <class T>
	void operator()(const char* key, T& value) {
		if (const auto it = in.find(key); it != in.end()) decode(*it, value);
	}
	template <class T>
	void operator()(const char* key, std::optional<T>& value) {
		if (const auto it = in.find(key); it != in.end()) decode(*it, value.emplace());
	}
};

//R は T か const T。項目を増やしたらここへ足す
template <class R, class V>
void each_field(R& r, V& v) {
	using T = std::remove_const_t<R>;
	if constexpr (std::same_as<T, Work>) {
		v("id", r.id), v("tenant", r.tenant), v("project", r.project), v("title", r.title), v("basis", r.basis), v("publication", r.publication);
		v("open", r.open), v("lastRun", r.last_run), v("createdAt", r.created_at);
	} else if constexpr (std::same_as<T, Step>) {
		v("id", r.id), v("state", r.state), v("idem", r.idem), v("inputHash", r.input_hash), v("pin", r.pin), v("args", r.args);
		v("attempt", r.attempt), v("reissues", r.reissues), v("rounds", r.rounds), v("fallbackUsed", r.fallback_used), v("previous", r.previous), v("decision", r.decision);
		v("enteredAt", r.entered_at), v("lostAt", r.lost_at), v("probes", r.probes);
	} else if constexpr (std::same_as<T, CancelIntent>) {
		v("id", r.id), v("reason", r.reason), v("by", r.by), v("requestedAt", r.requested_at), v("validUntil", r.valid_until);
		v("tries", r.tries), v("accepted", r.accepted), v("givenUp", r.given_up), v("note", r.note);
	} else if constexpr (std::same_as<T, Conflict>) {
		v("kick", r.kick), v("what", r.what), v("result", r.result), v("from", r.from), v("reason", r.reason), v("message", r.message);
		v("checking", r.checking);
	} else if constexpr (std::same_as<T, Run>) {
		v("id", r.id), v("work", r.work), v("tenant", r.tenant), v("project", r.project), v("flow", r.flow), v("flowRev", r.flow_rev);
		v("flowDigest", r.flow_digest), v("startKey", r.start_key), v("entity", r.entity), v("startedBy", r.started_by), v("requester", r.requester);
		v("root", r.root), v("parent", r.parent), v("replayOf", r.replay_of), v("status", r.status), v("reason", r.reason), v("message", r.message), v("state", r.state);
		v("stateRevision", r.state_revision), v("step", r.step), v("activeKick", r.active_kick), v("visits", r.visits), v("inputs", r.inputs);
		v("refs", r.refs), v("pins", r.pins), v("criteria", r.criteria), v("met", r.met), v("cancel", r.cancel), v("conflict", r.conflict), v("pausedFrom", r.paused_from);
		v("createdAt", r.created_at), v("updatedAt", r.updated_at), v("finishedAt", r.finished_at);
	} else if constexpr (std::same_as<T, Kick>) {
		v("id", r.id), v("work", r.work), v("run", r.run), v("step", r.step), v("state", r.state), v("root", r.root), v("parent", r.parent);
		v("previous", r.previous), v("tenant", r.tenant), v("project", r.project), v("pin", r.pin), v("args", r.args), v("attempt", r.attempt);
		v("idem", r.idem), v("inputHash", r.input_hash), v("taskRevision", r.task_revision), v("operator", r.operator_id), v("approval", r.approval), v("observation", r.observation);
		v("disposition", r.disposition), v("refused", r.refused), v("execution", r.execution), v("snapshot", r.snapshot), v("result", r.result);
		v("told", r.told), v("throughSeq", r.through_seq), v("sendAfter", r.send_after), v("probeAt", r.probe_at), v("acceptBy", r.accept_by), v("deadline", r.deadline);
		v("createdAt", r.created_at), v("sentAt", r.sent_at);
	} else {
		static_assert(std::same_as<T, Decision>);
		v("id", r.id), v("rev", r.rev), v("work", r.work), v("run", r.run), v("tenant", r.tenant), v("project", r.project), v("step", r.step);
		v("stateRevision", r.state_revision), v("role", r.role), v("command", r.command), v("reason", r.reason), v("taskRevision", r.task_revision);
		v("pin", r.pin), v("inputHash", r.input_hash), v("policyRev", r.policy_rev), v("attempt", r.attempt), v("idem", r.idem);
		v("expiresAt", r.expires_at), v("status", r.status), v("choice", r.choice), v("settledBy", r.settled_by), v("settledAt", r.settled_at);
		v("approval", r.approval), v("kick", r.kick), v("createdAt", r.created_at);
	}
}

template <class T>
Json write(const T& value) {
	Writer writer;
	each_field(value, writer);
	return std::move(writer.out);
}
template <class T>
T load(const Json& value) {
	T out;
	Loader loader{value};
	each_field(out, loader);
	return out;
}

Json encode(const Step& v) { return write(v); }
Json encode(const CancelIntent& v) { return write(v); }
Json encode(const Conflict& v) { return write(v); }
void decode(const Json& j, Step& v) { v = load<Step>(j); }
void decode(const Json& j, CancelIntent& v) { v = load<CancelIntent>(j); }
void decode(const Json& j, Conflict& v) { v = load<Conflict>(j); }

constexpr const char* kApprovalStates[] = {"ready", "used", "unused"};

} // namespace

Json to_json(const Work& value) { return write(value); }
Json to_json(const Run& value) { return write(value); }
Json to_json(const Kick& value) { return write(value); }
Json to_json(const Decision& value) { return write(value); }
Json to_json(const Approval& value) {
	return {{"id", value.id}, {"decision", value.decision}, {"approver", value.approver}, {"kick", value.kick}, {"expiresAt", value.expires_at},
		{"state", kApprovalStates[static_cast<std::size_t>(value.state)]}, {"createdAt", value.created_at}};
}

Work work_from(const Json& value) { return load<Work>(value); }
Run run_from(const Json& value) { return load<Run>(value); }
Kick kick_from(const Json& value) { return load<Kick>(value); }
Decision decision_from(const Json& value) { return load<Decision>(value); }
Approval approval_from(const Json& value) {
	Approval out{value.at("id").get<std::string>(), value.at("decision").get<std::string>(), value.at("approver").get<std::string>(), value.at("kick").get<std::string>(),
		value.at("expiresAt").get<std::int64_t>(), Approval::State::ready, value.at("createdAt").get<std::int64_t>()};
	const auto state = value.at("state").get<std::string>();
	if (state == "used") out.state = Approval::State::used;
	else if (state == "unused") out.state = Approval::State::unused;
	else if (state != "ready") throw std::runtime_error("ana ledger: unknown approval state: " + state);
	return out;
}

} // namespace concordia::ana
