// Domain: service-chain
#include "chain/compute_operations.hpp"

#include "ana/contract/primitives.hpp"
#include "chain/json_bridge.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <condition_variable>
#include <utility>

namespace concordia::chain {

using excubitor::ComputeError;
using excubitor::ComputeFile;
using excubitor::ComputeKind;
using excubitor::ComputeSettled;
using lapilli::Json;
using End = ComputeSettled::End;

namespace {

//初めの頼みと、聞き直した頼み。聞き直しでは、前のチェーンで仕事が始まっているかもしれない
constexpr const char* kFirst = "ask";
constexpr const char* kAgain = "again";
constexpr const char* kInterrupted = "interrupted";
constexpr std::int64_t kLeastAgainMs = 600000;	//短い頼みでも、Excubitor が起動し直すまでは聞き直す

const Json* member(const Json& value, const char* key) {
	if (!value.is_object()) return nullptr;
	const auto found = value.find(key);
	return found != value.end() ? &*found : nullptr;
}
std::string text_of(const Json& value, const char* key) {
	const auto* found = member(value, key);
	return found != nullptr && found->is_string() ? found->get<std::string>() : std::string();
}

//断りの理由の語。無ければ番号から
ComputeError refusal(const celeritas::Refused& refused) {
	if (refused.diagnostics.is_array() && !refused.diagnostics.items().empty()) {
		const auto* code = refused.diagnostics.items().front().find("code");
		if (code != nullptr && code->is_string()) return {code->as_string(), refused.retryable};
	}
	switch (refused.code) {
	case kComputeUnauthenticatedCode: return {excubitor::kComputeUnauthenticated, true};
	case kComputeInvalidCode: return {excubitor::kComputeInvalid, false};
	case kComputeForbiddenCode: return {excubitor::kComputeForbidden, false};
	case kComputeBusyCode: return {excubitor::kComputeBusy, true};
	default: return {"error-" + std::to_string(refused.code), refused.retryable};
	}
}

const char* name_of(End end) {
	switch (end) {
	case End::succeeded: return "succeeded";
	case End::failed: return "failed";
	case End::cancelled: return "cancelled";
	case End::unknown: break;
	}
	return "unknown";
}

Json job_in(const Json& answer) {
	const auto* job = member(answer, "job");
	if (job == nullptr) throw ComputeError(excubitor::kComputeUnanswered, true);
	return *job;
}
std::string name_in(const char* run, const std::string& site, const std::string& key) { return std::string(run) + " " + site + " " + key; }
//中身を比べるため。項目の順は、呼ぶ側が同じに作る
std::string digest(const Json& params) { return lapilli::crypto::sha256_hex(params.dump()); }

} // namespace

struct ComputeOperations::Task {
	Task(const ComputeRun& of, std::string run_id, std::string key_text, std::string site_text, std::string digest_text, std::int64_t until_ms)
		: kind(of), run(std::move(run_id)), key(std::move(key_text)), site(std::move(site_text)), content(std::move(digest_text)), until(until_ms) {}
	const ComputeRun& kind;
	const std::string run;
	const std::string key;
	const std::string site;
	const std::string content;	//頼みの中身の digest
	const std::int64_t until;	//これを過ぎたら聞き直さない

	std::mutex mutex;
	std::condition_variable changed;
	int waiting = 0;	//受け付けられるのを待っている人
	std::optional<Json> accepted;	//受け付けた単位の結果
	bool stopped = false;
	std::optional<ComputeSettled> ending;
	bool retryable = false;	//ending の理由は、時間を置けば通りうる

	void stop_waiting() {
		{
			const std::lock_guard lock(mutex);
			stopped = true;
		}
		changed.notify_all();
	}
};

ComputeOperations::ComputeOperations(ComputeOperationsOptions options, Deps deps)
	: options_(std::move(options)), deps_(std::move(deps)), threads_(options_.max_followed) {}
ComputeOperations::~ComputeOperations() { stop(); }

void ComputeOperations::log(const std::string& message) const {
	if (deps_.log) deps_.log("chain: " + message);
}

// ---- 頼む ----

Json ComputeOperations::submit_aws(const Json& job) { return submit(kAwsRun, {}, text_of(job, "job_id"), Json{{"job", job}}); }
Json ComputeOperations::submit_colab(const std::string& site, const Json& job) {
	return submit(kColabRun, site, text_of(job, "idempotencyKey"), Json{{"site", site}, {"job", job}});
}
void ComputeOperations::dispatch_build(const std::string& request_id) { (void)submit(kBuildRun, {}, request_id, Json{{"requestId", request_id}}); }

Json ComputeOperations::submit(const ComputeRun& kind, const std::string& site, const std::string& key, Json params) {
	if (key.empty() || !SingleCaller::carries(params)) throw ComputeError(excubitor::kComputeInvalid, false);
	const auto content = digest(params);
	const auto name = name_in(kind.name, site, key);
	std::shared_ptr<Task> task;
	std::optional<OperationLedger::Operation> asked;
	{
		const std::lock_guard lock(mutex_);
		std::erase_if(tasks_, [](const auto& row) { return row.second.expired(); });
		if (const auto found = tasks_.find(name); found != tasks_.end()) task = found->second.lock();
		if (task) {
			bool ended = false;
			{
				const std::lock_guard state(task->mutex);
				ended = task->ending.has_value();
				if (!ended && task->content != content) throw ComputeError(excubitor::kComputeOtherWork, false);
				if (!ended) ++task->waiting;
			}
			if (ended) task.reset();	//もう一度聞けば、Excubitor が今の仕事で答える。鍵を離してから手放す (最後の持ち主かもしれない)
		}
		if (!task) {
			const auto until = deps_.now_ms() + std::max<std::int64_t>(kind.operation.timeout_ms, kLeastAgainMs);
			task = std::make_shared<Task>(kind, deps_.new_id(), key, site, content, until);
			task->waiting = 1;	//頼む前に数える。すぐ断られた時に、待つ前の人へ settled で二重に知らせないため
			deps_.ledger->open_run(task->run, kind.name, Json{{"key", key}, {"site", site}, {"until", until}, {"content", content}});
			asked = next_order(*task, kFirst, params);
			tasks_[name] = task;
		}
	}
	if (asked) {
		log("頼む run=" + task->run + " kind=" + kind.name + " key=" + key);
		launch(task, std::move(*asked), true);
	}
	std::unique_lock lock(task->mutex);
	const bool come = task->changed.wait_for(lock, std::chrono::milliseconds(options_.submit_wait_ms), [&] { return task->accepted || task->ending || task->stopped; });
	--task->waiting;
	if (task->accepted) return *task->accepted;
	if (!come) throw ComputeError(excubitor::kComputeUnanswered, false, true);	//終わったら settled で渡す
	if (!task->ending) throw ComputeError(excubitor::kComputeStopping, false, true);
	throw ComputeError(task->ending->reason, task->retryable, task->ending->end == End::unknown);
}

OperationLedger::Operation ComputeOperations::order(const ComputeOperation& operation, const std::string& run, const std::string& call, const char* step,
	Json params) const {
	const auto now = deps_.now_ms();
	OperationLedger::Operation out;
	out.kick = deps_.new_id();
	out.run = run;
	out.step = step;
	out.call = call;
	out.deadline = now + operation.timeout_ms + options_.accept_ms;
	out.accept_by = now + options_.accept_ms;
	out.wait_ms = operation.wait_ms;
	params["ctx"] = Json{{"chain", run}, {"call", call}, {"unitLimit", operation.unit_limit}, {"waitMs", operation.wait_ms}, {"deadline", ana::format_time(out.deadline)}};
	out.order = std::move(params);
	return out;
}

OperationLedger::Operation ComputeOperations::next_order(const Task& task, const char* step, Json params) {
	auto out = order(task.kind.operation, task.run, deps_.ledger->next_call(task.run), step, std::move(params));
	deps_.ledger->add(out);
	return out;
}

void ComputeOperations::launch(const std::shared_ptr<Task>& task, OperationLedger::Operation operation, bool fresh) {
	const auto kick = operation.kick;
	const auto started = threads_.start([this, task, order = std::move(operation), fresh] { pursue(task, order, fresh); });
	if (started == WorkThreads::Started::yes) return;
	//送る前にあふれた。続きを受け取る物と、止まる途中の物は、控えに残して次の起動で続ける
	if (started == WorkThreads::Started::stopping || !fresh) return task->stop_waiting();
	deps_.ledger->finish(kick, Json{{"end", "failed"}});
	settle(task, {.kind = task->kind.kind, .key = task->key, .site = task->site, .end = End::failed, .reason = excubitor::kComputeTooMany}, true);
}

Followed ComputeOperations::ask_chain(const OperationLedger::Operation& operation, bool fresh, const ComputeOperation& spec, const FollowTiming& timing,
	const std::function<void(const portus::ChainCall&)>& advanced) {
	const FollowDeps deps{.peer = deps_.peer,
		.service_auth = deps_.service_auth,
		.auth_refused = deps_.auth_refused,
		.now_ms = deps_.now_ms,
		.advanced = advanced,
		.stop = &stop_,
		.spec = {.operation = spec.number, .contract_version = kComputeVersion, .unauthenticated = kComputeUnauthenticatedCode, .resend_absent = true}};
	auto followed = follow(operation, fresh, deps, timing);
	//資格が切れていた。取り直して、同じ番号でもう一度だけ
	if (followed.end == FollowEnd::refused && followed.refused->code == kComputeUnauthenticatedCode) followed = follow(operation, true, deps, timing);
	return followed;
}

bool ComputeOperations::hear(const std::shared_ptr<Task>& task, const OperationLedger::Operation& operation, const portus::ChainCall& call) {
	deps_.ledger->save_envelope(operation.kick, Json{{"seq", call.read_request().after_seq}, {"chainState", portus::to_string(call.state())}});
	const char* const unit = task->kind.operation.accepted_by;
	std::optional<Json> accepted;
	if (unit == nullptr) accepted = Json::object();
	for (const auto& [id, row] : call.units()) {
		if (unit != nullptr && row.name == unit && row.status == portus::UnitStatus::succeeded) accepted = row.result ? from_portus(*row.result) : Json::object();
	}
	if (!accepted) return false;
	{
		const std::lock_guard lock(task->mutex);
		if (task->accepted) return true;
		task->accepted = std::move(accepted);
	}
	task->changed.notify_all();
	return true;
}

//一つのチェーンの終わり
struct ComputeOperations::Heard {
	ComputeSettled settled;
	bool stopped = false;
	bool again = false;	//仕事は続いているかもしれない。新しいチェーンで聞き直す
	bool retryable = false;
};

//before: 前のチェーンで始まっているかもしれない。here: このチェーンで受け付けられた。fresh: 控えの続きではない
ComputeOperations::Heard ComputeOperations::read_end(const Task& task, const Followed& followed, bool before, bool here, bool fresh) {
	Heard out;
	auto& settled = out.settled;	//end の初めの値は unknown
	settled.kind = task.kind.kind;
	settled.key = task.key;
	settled.site = task.site;
	switch (followed.end) {
	case FollowEnd::stopped: out.stopped = true; break;
	case FollowEnd::unknown:
		settled.reason = excubitor::kComputeUnanswered;
		out.again = true;
		break;
	case FollowEnd::not_accepted:
		settled.reason = excubitor::kComputeUnreachable;
		out.retryable = true;
		//控えの続きなら、前の回で届いた後に、相手がチェーンの記録を片付けたのかもしれない
		if (before || !fresh) out.again = true;
		else settled.end = End::failed;
		break;
	case FollowEnd::refused: {
		const auto why = refusal(*followed.refused);
		settled.reason = why.reason();
		out.retryable = why.retryable();
		if (before) out.again = why.retryable();
		else settled.end = End::failed;
		break;
	}
	case FollowEnd::finished: {
		if (followed.call.data()) settled.data = from_portus(*followed.call.data());
		const auto state = followed.call.state();
		if (state == portus::ChainState::succeeded) {
			settled.end = End::succeeded;
			break;
		}
		const auto* root = followed.call.root();
		const auto* problem = first_failure(followed.call);
		settled.reason = problem != nullptr ? problem->kind : portus::to_string(state);
		out.retryable = problem != nullptr && problem->retryable;
		//根の理由が interrupted なら、Excubitor が途中で再起動した。拠点の再起動は、根では child-failed になる
		out.again = root != nullptr && root->error && root->error->kind == kInterrupted;
		const bool known = !out.again && state != portus::ChainState::timed_out && root != nullptr && root->effect.value_or(portus::UnitEffect::unknown) != portus::UnitEffect::unknown;
		if (known && (here || !before)) settled.end = state == portus::ChainState::cancelled ? End::cancelled : End::failed;
		break;
	}
	}
	return out;
}

void ComputeOperations::pursue(const std::shared_ptr<Task>& task, OperationLedger::Operation operation, bool fresh) {
	bool before = operation.step == kAgain;
	for (int asked = 0;; ++asked) {
		bool here = false;
		const auto followed = ask_chain(operation, fresh, task->kind.operation, options_.timing,
			[&](const portus::ChainCall& call) { here = hear(task, operation, call) || here; });
		auto heard = read_end(*task, followed, before, here, fresh);
		if (heard.stopped) return task->stop_waiting();
		if (!heard.again || asked >= options_.again_limit || deps_.now_ms() >= task->until) {
			deps_.ledger->finish(operation.kick, Json{{"end", name_of(heard.settled.end)}, {"reason", heard.settled.reason}});
			return settle(task, std::move(heard.settled), heard.retryable);
		}
		log("聞き直す run=" + task->run + " reason=" + heard.settled.reason);
		if (stop_.wait_for(std::chrono::milliseconds(options_.again_ms))) return task->stop_waiting();
		auto params = operation.order;
		params.erase("ctx");
		operation = next_order(*task, kAgain, std::move(params));
		before = fresh = true;
	}
}

void ComputeOperations::settle(const std::shared_ptr<Task>& task, ComputeSettled settled, bool retryable) {
	deps_.ledger->close_run(task->run);
	bool told = false;	//受け付けられなかったことを、待っている人が受け取る
	{
		const std::lock_guard lock(task->mutex);
		told = task->waiting > 0 && !task->accepted;
		task->retryable = retryable;
		task->ending = settled;
	}
	task->changed.notify_all();
	log("終わり run=" + task->run + " end=" + name_of(settled.end) + (settled.reason.empty() ? std::string() : " reason=" + settled.reason));
	if (told || !deps_.settled) return;
	try {
		deps_.settled(settled);
	} catch (const std::exception& error) {
		log("結果を渡せない run=" + task->run + ": " + error.what());
	}
}

void ComputeOperations::resume() {
	for (const auto& work : deps_.ledger->open_runs()) {
		const ComputeRun* kind = nullptr;
		for (const auto* row : {&kAwsRun, &kColabRun, &kBuildRun}) {
			if (work.kind == row->name) kind = row;
		}
		if (kind == nullptr) continue;
		auto order = deps_.ledger->latest(work.id, kAgain);
		if (!order) order = deps_.ledger->latest(work.id, kFirst);
		if (!order || order->result) {
			//頼む前に落ちたか、終わりまで書いた後に落ちた
			deps_.ledger->close_run(work.id);
			continue;
		}
		const auto* until = member(work.input, "until");
		auto task = std::make_shared<Task>(*kind, work.id, text_of(work.input, "key"), text_of(work.input, "site"), text_of(work.input, "content"),
			until != nullptr && until->is_number_integer() ? until->get<std::int64_t>() : 0);
		{
			const std::lock_guard lock(mutex_);
			tasks_[name_in(kind->name, task->site, task->key)] = task;
		}
		log("続きを受け取る run=" + work.id + " kind=" + work.kind);
		launch(task, std::move(*order), false);
	}
}

void ComputeOperations::stop() {
	stop_.stop();
	threads_.stop();
}

// ---- 読む・止める ----

Json ComputeOperations::ask_once(std::uint16_t operation, const Json& params, std::chrono::milliseconds wait, bool changes) const {
	if (!SingleCaller::carries(params)) throw ComputeError(excubitor::kComputeInvalid, false);
	const auto answer = deps_.single(operation, params, wait);
	if (answer.body) return from_portus(*answer.body);
	if (answer.refused) throw refusal(*answer.refused);
	const bool sent = answer.lost != celeritas::Lost::NotSent;
	throw ComputeError(sent ? excubitor::kComputeUnanswered : excubitor::kComputeUnreachable, true, sent && changes);
}

Json ComputeOperations::ask_site(const ComputeOperation& operation, Json params, bool changes) {
	if (!SingleCaller::carries(params)) throw ComputeError(excubitor::kComputeInvalid, false);
	const auto asked = order(operation, deps_.new_id(), "1.1", kFirst, std::move(params));
	auto timing = options_.timing;
	timing.give_up_ms = std::min(timing.give_up_ms, timing.margin_ms);	//人が待っている
	const auto followed = ask_chain(asked, true, operation, timing, {});
	switch (followed.end) {
	case FollowEnd::stopped: throw ComputeError(excubitor::kComputeStopping, false, changes);
	case FollowEnd::unknown: throw ComputeError(excubitor::kComputeUnanswered, true, changes);
	case FollowEnd::not_accepted: throw ComputeError(excubitor::kComputeUnreachable, true);
	case FollowEnd::refused: throw refusal(*followed.refused);
	case FollowEnd::finished: break;
	}
	if (followed.call.state() == portus::ChainState::succeeded && followed.call.data()) return from_portus(*followed.call.data());
	const auto* problem = first_failure(followed.call);
	const auto* root = followed.call.root();
	const bool unknown = changes && (root == nullptr || root->effect.value_or(portus::UnitEffect::unknown) == portus::UnitEffect::unknown);
	throw ComputeError(problem != nullptr ? problem->kind : portus::to_string(followed.call.state()), problem == nullptr || problem->retryable, unknown);
}

Json ComputeOperations::aws_targets() { return ask_once(kAwsTargetList, Json::object(), options_.read_wait, false); }
Json ComputeOperations::aws_job(const std::string& operation_id) { return job_in(ask_once(kAwsJobRead, Json{{"operationId", operation_id}}, options_.read_wait, false)); }
Json ComputeOperations::aws_job_of(const std::string& job_id) { return job_in(ask_once(kAwsJobRead, Json{{"jobId", job_id}}, options_.read_wait, false)); }
Json ComputeOperations::aws_cancel(const std::string& operation_id) { return job_in(ask_once(kAwsJobCancel, Json{{"operationId", operation_id}}, options_.read_wait, true)); }
Json ComputeOperations::colab_job(const std::string& site, const std::string& id) { return ask_site(kColabJobRead, Json{{"site", site}, {"id", id}}, false); }
Json ComputeOperations::colab_cancel(const std::string& site, const std::string& id) { return ask_site(kColabJobCancel, Json{{"site", site}, {"id", id}}, true); }
Json ComputeOperations::colab_files(const std::string& site, const std::string& id) { return ask_site(kColabJobCollect, Json{{"site", site}, {"id", id}}, false); }

ComputeFile ComputeOperations::colab_file(const std::string& site, const std::string& id, const std::string& name) {
	const auto note = ask_site(kColabJobCollect, Json{{"site", site}, {"id", id}, {"name", name}}, false);
	const auto* bytes = member(note, "bytes");
	const auto mismatch = [] { return ComputeError(excubitor::kComputeContentMismatch, false); };
	if (bytes == nullptr || !bytes->is_number_integer() || bytes->get<std::int64_t>() < 0) throw mismatch();
	const auto length = static_cast<std::uint64_t>(bytes->get<std::int64_t>());
	if (length > kLargestArtifact || text_of(note, "name") != name) throw mismatch();
	ComputeFile out{.name = name, .sha256 = text_of(note, "sha256"), .content = {}};
	for (bool last = false; !last;) {
		const auto piece = ask_once(kFileRead, Json{{"ref", text_of(note, "ref")}, {"offset", static_cast<std::int64_t>(out.content.size())}}, options_.file_wait, false);
		const auto data = lapilli::crypto::base64_decode(text_of(piece, "data"));
		const auto* end = member(piece, "last");
		if (!data || end == nullptr || !end->is_boolean()) throw mismatch();
		last = end->get<bool>();
		//進まない答えと、知らされたより長い中身で、終わらなくなるのを防ぐ
		if ((data->empty() && !last) || data->size() > length - out.content.size()) throw mismatch();
		out.content += *data;
	}
	if (out.content.size() != length || lapilli::crypto::sha256_hex(out.content) != out.sha256) throw mismatch();
	return out;
}

} // namespace concordia::chain
