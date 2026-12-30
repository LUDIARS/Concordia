// Domain: service-chain
#include "chain/service_operations.hpp"

#include "chain/json_bridge.hpp"
#include "chain/service_link.hpp"

#include <lapilli/text.hpp>
#include <portus/cbor.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <utility>

namespace concordia::chain {

using excubitor::WorkEnd;
using excubitor::WorkResult;
using excubitor::WorkStep;
using lapilli::Json;

namespace {

constexpr std::array<std::pair<WorkEnd, const char*>, 5> kEnds{{{WorkEnd::succeeded, "succeeded"}, {WorkEnd::failed, "failed"},
	{WorkEnd::not_started, "not_started"}, {WorkEnd::unknown, "unknown"}, {WorkEnd::stopped, "stopped"}}};
//人に見せるビルドの出力。一つの通知に収まる長さ
constexpr long long kOutputTail = 240;
constexpr const char* kUnknownReason = "Excubitor の答えが途切れ、結果が分かりません";

//service-control.md の単位の名前 → 人が読む名前
constexpr std::array<std::pair<const char*, const char*>, 6> kUnits{{{"check", "登録の確かめ"}, {"prepare-env", "環境変数の用意"}, {"build", "ビルド"},
	{"stop-process", "停止"}, {"spawn", "起動"}, {"health-check", "死活の確かめ"}}};

//単位を始める前に決まる失敗 (service-control.md の理由)。サービスには触っていないので、頼み直してよい
constexpr std::array<std::pair<const char*, const char*>, 6> kUntouched{{{"service-busy", "同じサービスのほかの操作が動いています"},
	{"daily-update-active", "Excubitor の毎日の更新が動いています"}, {"supervisor-unavailable", "Excubitor の監督役につながりません"},
	{"supervisor-outdated", "Excubitor の監督役の版が古く、この操作を受けません"}, {"catalog-changed", "Excubitor の登録が途中で変わりました"},
	{"vault-unavailable", "環境変数の保管庫につながりません"}}};

const char* untouched_text(const std::string& kind) {
	const auto found = std::ranges::find_if(kUntouched, [&kind](const auto& row) { return kind == row.first; });
	return found == kUntouched.end() ? nullptr : found->second;
}
//受け付けた後に、何もしないまま終わった
bool nothing_done(const portus::ChainCall& call) {
	const auto* root = call.root();
	return call.state() == portus::ChainState::failed && root && root->error && root->effect == portus::UnitEffect::none &&
		(root->error->retryable || untouched_text(root->error->kind) != nullptr);
}

const char* unit_text(const std::string& name) {
	const auto found = std::ranges::find_if(kUnits, [&name](const auto& row) { return name == row.first; });
	return found == kUnits.end() ? "途中の処理" : found->second;
}

WorkResult ended(WorkEnd end, std::string reason) {
	WorkResult out;
	out.end = end;
	out.reason = std::move(reason);
	return out;
}

//失敗した単位と、その理由。相手の文は、ビルドの出力の末尾だけを使う
std::string failure_text(const portus::ChainCall& call) {
	if (const auto* root = call.root(); root && root->error) {
		if (const char* const text = untouched_text(root->error->kind)) return text;
		//途中の単位の行も failed で届くが、そこが悪かったとは言えない
		if (root->error->kind == "interrupted") return "途中で Excubitor が再起動し、結果が分かりません";
		if (root->status == portus::UnitStatus::timed_out) return "期限までに終わらず、結果が分かりません";
	}
	const portus::ChainUnit* failed = nullptr;
	for (const auto& [id, unit] : call.units()) {
		if (&unit == call.root() || (unit.status != portus::UnitStatus::failed && unit.status != portus::UnitStatus::timed_out)) continue;
		if (failed == nullptr || unit.seq < failed->seq) failed = &unit;
	}
	if (failed == nullptr) {
		const auto* root = call.root();
		return std::string("Excubitor が失敗と答えました") + (root && root->error ? " (" + root->error->kind + ")" : "");
	}
	std::string out = std::string(unit_text(failed->name)) + "に失敗しました";
	out += " (" + (failed->error ? failed->error->kind : std::string(portus::to_string(failed->status))) + ")";
	if (failed->result) {
		const auto& tail = failed->result->at("outputTail").as_string();
		if (!tail.empty()) out += ": " + lapilli::text::js_slice(tail, -kOutputTail);
	}
	return out;
}

//<run>.<step> → <run>.<step>.2 → <run>.<step>.3
std::string next_idem(const std::string& idem, const std::string& base) {
	int nth = 1;
	if (idem.size() > base.size() + 1) std::from_chars(idem.data() + base.size() + 1, idem.data() + idem.size(), nth);
	return base + "." + std::to_string(nth + 1);
}

//人とログに見せる、今の姿の写し
Json envelope_json(const portus::ChainCall& call) {
	Json units = Json::array();
	for (const auto& [id, unit] : call.units()) units.push_back(from_portus(portus::to_json(unit)));
	Json out{{"seq", call.read_request().after_seq}, {"chainState", portus::to_string(call.state())}, {"trace", std::move(units)}};
	if (call.data()) out["data"] = from_portus(*call.data());
	return out;
}

} // namespace

Json to_json(const WorkResult& result) {
	const auto name = std::ranges::find(kEnds, result.end, &std::pair<WorkEnd, const char*>::first);
	Json out{{"end", name->second}, {"outcome", result.outcome}, {"reason", result.reason}};
	if (result.running) out["running"] = *result.running;
	return out;
}

WorkResult work_result(const Json& value) {
	WorkResult out;
	const auto text = [&value](const char* key) {
		const auto found = value.find(key);
		return found != value.end() && found->is_string() ? found->get<std::string>() : std::string();
	};
	if (!value.is_object()) return ended(WorkEnd::unknown, kUnknownReason);
	const auto end = text("end");
	for (const auto& [known, name] : kEnds) {
		if (end == name) out.end = known;
	}
	out.outcome = text("outcome");
	out.reason = text("reason");
	if (const auto running = value.find("running"); running != value.end() && running->is_boolean()) out.running = running->get<bool>();
	return out;
}

ServiceOperations::ServiceOperations(ServiceOperationsOptions options, Deps deps) : options_(std::move(options)), deps_(std::move(deps)) {}

void ServiceOperations::stop() { stop_.stop(); }

void ServiceOperations::log(const std::string& message) const {
	if (deps_.log) deps_.log("chain: " + message);
}

bool ServiceOperations::pause(std::int64_t ms) {
	std::mutex mutex;
	std::condition_variable changed;
	bool woken = false;
	const auto id = stop_.add([&] {
		const std::lock_guard lock(mutex);
		woken = true;
		changed.notify_all();
	});
	{
		std::unique_lock lock(mutex);
		changed.wait_for(lock, std::chrono::milliseconds(ms), [&woken] { return woken; });
	}
	stop_.remove(id);
	return !stop_.stopped();
}

std::string ServiceOperations::open(const std::string& kind, const Json& input) {
	const auto id = deps_.new_id();
	deps_.ledger->open_run(id, kind, input);
	return id;
}

void ServiceOperations::close(const std::string& work) { deps_.ledger->close_run(work); }

std::vector<excubitor::Work> ServiceOperations::pending() { return deps_.ledger->open_runs(); }

WorkResult ServiceOperations::operate(const std::string& work, const WorkStep& order) {
	const auto kind = deps_.ledger->kind_of(work);
	const auto known = kind ? start_of(*kind, work) : std::nullopt;
	if (!known) return ended(WorkEnd::not_started, "控えの無い仕事です");
	const Start& start = *known;
	const auto stopped = [] { return ended(WorkEnd::stopped, excubitor::kWorkStoppedText); };
	const auto give_up = deps_.now_ms() + options_.busy_give_up_ms;
	Next next{.idem = start.run + "." + order.step, .previous_kick = {}};
	std::string kick;	//最後に頼んだ物
	std::optional<Attempt> attempt;
	//前の回で頼んだ物があれば、その続きから
	if (const auto before = deps_.ledger->latest(start.run, order.step)) {
		if (before->result) return work_result(*before->result);
		log("続きを受け取る run=" + start.run + " step=" + order.step + " service=" + order.code);
		kick = before->kick;
		next.idem = before->order.value("idem", next.idem);
		attempt = pursue(*before, false);
	}
	bool again = true;	//宣言か資格が古かったときのやり直しは、一度だけ
	while (true) {
		if (stop_.stopped()) return stopped();
		if (attempt) {
			if (attempt->result.end == WorkEnd::stopped) return stopped();
			const bool retry = (attempt->busy && deps_.now_ms() < give_up) || (attempt->again && std::exchange(again, false));
			if (!retry) {
				if (!kick.empty()) deps_.ledger->finish(kick, to_json(attempt->result));
				return attempt->result;
			}
			//受け付けられた物は、その idem で終わっている。新しい仕事として頼む
			if (attempt->accepted) next = {.idem = next_idem(next.idem, start.run + "." + order.step), .previous_kick = {}};
			else next.previous_kick = kick;
			if (attempt->busy && !pause(options_.busy_retry_ms)) return stopped();
		}
		attempt = begin(start, order, next, kick);
	}
}

std::optional<ServiceOperations::Declared> ServiceOperations::declared(const std::string& run, std::string& reason) {
	{
		const std::lock_guard lock(mutex_);
		if (declared_) return declared_;
	}
	const auto give_up = deps_.now_ms() + options_.accept_ms;
	std::int64_t wait = options_.timing.first_retry_ms;
	while (!stop_.stopped()) {
		const auto auth = deps_.service_auth();
		auto body = portus::cbor_encode(to_portus(describe_params(options_.tenant, options_.project, run, kExcubitorService))).bytes;
		celeritas::Answer answer;
		if (auth.empty()) {
			reason = "Concordia の資格を Cernere から受け取れません";
		} else if (body) {
			answer = ask({.operation = kDescribe, .contract_version = kOperationsVersion, .service_auth = auth, .subject_auth = {}, .params = std::move(*body)},
				std::chrono::milliseconds(options_.answer_ms), deps_.peer, stop_);
			reason = "Excubitor につながりません";
		}
		if (answer.refused) {
			if (answer.refused->code == kUnauthenticated) deps_.auth_refused();
			reason = refusal_text(*answer.refused);
			if (!answer.refused->retryable) return std::nullopt;
		}
		if (answer.body) {
			const auto reply = ana::parse_describe_reply(from_portus(*answer.body).value("data", Json()));
			const auto catalog = reply ? ana::parse_catalog(reply->catalog) : std::unexpected(reply.error());
			if (!catalog || catalog->service != kExcubitorService || catalog->decl_rev != reply->decl_rev) {
				log("Excubitor の宣言を読めない" + (catalog ? std::string() : ": " + catalog.error().text()));
				reason = "Excubitor の宣言が契約に合いません";
				return std::nullopt;
			}
			Declared out{catalog->decl_rev, catalog->revision, {}};
			for (const auto& action : catalog->answers) out.actions.emplace(action.subject, action);
			const std::lock_guard lock(mutex_);
			declared_ = out;
			return out;
		}
		if (deps_.now_ms() + wait >= give_up || !pause(wait)) return std::nullopt;
		wait = std::min(wait * 2, options_.timing.longest_retry_ms);
	}
	return std::nullopt;
}

std::optional<ServiceOperations::Attempt> ServiceOperations::begin(const Start& start, const WorkStep& order, const Next& next, std::string& kick) {
	std::string reason;
	const auto known = declared(start.run, reason);
	if (!known) return Attempt{ended(stop_.stopped() ? WorkEnd::stopped : WorkEnd::not_started, reason)};
	const auto action = known->actions.find(subject_of(order.action));
	if (action == known->actions.end() || action->second.version.major != 1) {
		return Attempt{ended(WorkEnd::not_started, "Excubitor がこの操作をまだ受けません (版が古い)")};
	}
	const auto now = deps_.now_ms();
	ExecuteOrder out;
	out.tenant = options_.tenant;
	out.project = options_.project;
	out.chain = start.run;
	out.call = deps_.ledger->next_call(start.run);
	out.target.pin = {kExcubitorService, action->first, action->second.version, known->revision, known->decl_rev, kOperationsVersion};
	out.target.kick = deps_.new_id();
	out.start = start;
	out.step = order.step;
	out.idem = next.idem;
	out.args = Json{{"code", order.code}};
	if (order.action != excubitor::ServiceAction::stop) out.args["build"] = order.built ? "never" : "auto";
	const auto hash = ana::input_hash({.tenant = out.tenant, .project = out.project, .requester = kSelfService, .subject_ref = "service", .run = start.run,
		.step = order.step, .pin = out.target.pin, .args = out.args});
	if (!hash) return Attempt{ended(WorkEnd::not_started, "サービスの名前を要求に載せられません")};
	out.input_hash = *hash;
	out.accept_by = now + options_.accept_ms;
	//ちょうど timeoutMs にすると、届くまでの分だけ早く打ち切られる
	out.deadline = now + action->second.exec.timeout_ms + options_.accept_ms;
	out.wait_ms = action->second.exec.wait_ms;
	out.previous_kick = next.previous_kick;
	OperationLedger::Operation operation;
	operation.kick = out.target.kick;
	operation.run = start.run;
	operation.step = order.step;
	operation.call = out.call;
	operation.order = to_json(out);
	operation.accept_by = out.accept_by;
	operation.deadline = out.deadline;
	operation.wait_ms = out.wait_ms;
	deps_.ledger->add(operation);
	kick = operation.kick;
	log("頼む run=" + start.run + " step=" + order.step + " service=" + order.code + " subject=" + out.target.pin.subject);
	return pursue(operation, true);
}

ServiceOperations::Attempt ServiceOperations::pursue(const OperationLedger::Operation& operation, bool fresh) {
	const FollowDeps deps{.peer = deps_.peer,
		.service_auth = deps_.service_auth,
		.auth_refused = deps_.auth_refused,
		.now_ms = deps_.now_ms,
		.advanced = [this, &operation](const portus::ChainCall& call) { deps_.ledger->save_envelope(operation.kick, envelope_json(call)); },
		.stop = &stop_};
	const auto followed = follow(operation, fresh, deps, options_.timing);
	Attempt out{conclude(operation, followed)};
	//前の回の頼みが届いていなかった。始まっていないと決まったので、頼み直してよい
	out.again = !fresh && followed.end == FollowEnd::not_accepted;
	out.accepted = followed.end == FollowEnd::finished;
	if (out.accepted && nothing_done(followed.call)) out.busy = followed.call.root()->error->retryable;
	if (followed.end == FollowEnd::refused) {
		out.busy = followed.refused->retryable;
		out.again = followed.refused->code == kPinMismatch || followed.refused->code == kUnauthenticated;
		if (followed.refused->code == kPinMismatch) {
			const std::lock_guard lock(mutex_);
			declared_.reset();
		}
	}
	log("終わり run=" + operation.run + " step=" + operation.step + " end=" + to_json(out.result).at("end").get<std::string>() +
		(out.busy ? " (混雑)" : ""));
	return out;
}

WorkResult ServiceOperations::conclude(const OperationLedger::Operation& operation, const Followed& followed) const {
	switch (followed.end) {
	case FollowEnd::stopped: return ended(WorkEnd::stopped, {});
	case FollowEnd::unknown: return ended(WorkEnd::unknown, kUnknownReason);
	case FollowEnd::not_accepted: return ended(WorkEnd::not_started, "Excubitor に届きませんでした");
	case FollowEnd::refused: return ended(WorkEnd::not_started, refusal_text(*followed.refused));
	case FollowEnd::finished: break;
	}
	const auto& call = followed.call;
	const auto reply = call.data() ? ana::parse_execute_reply(from_portus(*call.data())) : std::unexpected(ana::ContractError{"data", "無い"});
	//頼んだ物の、根と食い違わない結果だけを使う
	const bool fits = reply && reply->result && reply->result->kick == operation.kick && reply->snapshot.result_id == reply->result->id &&
		(reply->result->status == ana::ExecStatus::succeeded) == (call.state() == portus::ChainState::succeeded);
	if (call.state() != portus::ChainState::succeeded) {
		//失敗は、終わりの封筒だけで決まる。結果を読めなくても、効果が分からないときだけ unknown にする
		const auto* root = call.root();
		const bool unsure = root && root->effect == portus::UnitEffect::unknown;
		return ended(unsure ? WorkEnd::unknown : nothing_done(call) ? WorkEnd::not_started : WorkEnd::failed, failure_text(call));
	}
	if (!fits) {
		log("Excubitor の結果が契約に合わない kick=" + operation.kick + (reply ? std::string() : ": " + reply.error().text()));
		return ended(WorkEnd::unknown, "Excubitor の結果が契約に合わず、読めません");
	}
	WorkResult out;
	out.end = WorkEnd::succeeded;
	out.outcome = reply->result->outcome.value_or("");
	if (const auto running = reply->result->refs.find("running"); running != reply->result->refs.end() && running->is_boolean()) {
		out.running = running->get<bool>();
	}
	return out;
}

} // namespace concordia::chain
