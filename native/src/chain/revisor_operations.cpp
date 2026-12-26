// Domain: service-chain
#include "chain/revisor_operations.hpp"

#include "ana/contract/primitives.hpp"
#include "chain/json_bridge.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace concordia::chain {

using lapilli::Json;
using pr::RevisorMergeError;
using pr::RevisorRequestError;
using pr::RevisorSettled;

namespace {

constexpr const char* kMergeRun = "revisor-merge";
constexpr const char* kSubmitRun = "revisor-submit";
constexpr const char* kReviewRun = "revisor-review";
//仕事の中で頼むのは一つだけ
constexpr const char* kStep = "ask";
constexpr const char* kContinuesText = "Revisor が続けています。終わったら知らせます";
constexpr const char* kStoppingText = "Concordia を止めています。起動し直した後に続け、結果を知らせます";

const RevisorOperation* operation_of(const std::string& kind) {
	if (kind == kMergeRun) return &kLocalPrMerge;
	if (kind == kSubmitRun) return &kLocalPrSubmit;
	return kind == kReviewRun ? &kLocalPrReview : nullptr;
}

std::string text_of(const Json& value, const char* key) {
	const auto found = value.is_object() ? value.find(key) : value.end();
	return value.is_object() && found != value.end() && found->is_string() ? found->get<std::string>() : std::string();
}
double number_of(const Json& value, const char* key) {
	const auto found = value.is_object() ? value.find(key) : value.end();
	return value.is_object() && found != value.end() && found->is_number() ? found->get<double>() : 0;
}

//初めに失敗した単位の理由。子の失敗を写しただけの物は飛ばす
std::string failure_kind(const portus::ChainCall& call) {
	const portus::ChainUnit* first = nullptr;
	for (const auto& [id, unit] : call.units()) {
		if (!unit.error || unit.status != portus::UnitStatus::failed || unit.error->kind == "child-failed") continue;
		if (first == nullptr || unit.seq < first->seq) first = &unit;
	}
	return first != nullptr ? first->error->kind : std::string();
}

template <class Table, class Key>
std::optional<std::string> code_in(const Table& table, const Key& key) {
	for (const auto& row : table) {
		if (key(row)) return row.code;
	}
	return std::nullopt;
}

} // namespace

//終わり方。受け付けられなかった物と失敗は error、分からない物は timed_out の error
struct RevisorOperations::Ending {
	bool stopped = false;
	std::optional<RevisorMergeError> error;
	Json data = Json(nullptr);	//根の data。無ければ null
};

struct RevisorOperations::Task {
	std::string run;
	std::string kind;
	std::string local_pr_id;	//提出では、受け付けの後に決まる
	std::string repository;

	std::mutex mutex;
	std::condition_variable changed;
	int waiting = 0;	//結果を待っている人
	bool left = false;	//待つのをやめた人がいる
	std::optional<Json> accepted;	//受け付けた。根の data (まだ無ければ空の map)
	std::optional<Ending> ending;

	//what が真になるか、終わるか、wait_ms が過ぎるまで。過ぎたら false
	bool wait(std::int64_t wait_ms, const std::function<bool()>& what) {
		std::unique_lock lock(mutex);
		++waiting;
		const bool come = changed.wait_for(lock, std::chrono::milliseconds(wait_ms), [&] { return ending || what(); });
		--waiting;
		left = left || !come;
		return come;
	}
};

RevisorOperations::RevisorOperations(RevisorOperationsOptions options, Deps deps) : options_(std::move(options)), deps_(std::move(deps)) {}
RevisorOperations::~RevisorOperations() { stop(); }

void RevisorOperations::log(const std::string& message) const {
	if (deps_.log) deps_.log("chain: " + message);
}

void RevisorOperations::merge(const std::string& id, const std::string& head_sha) {
	std::shared_ptr<Task> task;
	{
		const std::lock_guard lock(mutex_);
		if (const auto found = merges_.find(id); found != merges_.end()) task = found->second.lock();
	}
	if (task) {
		const std::lock_guard lock(task->mutex);
		if (task->ending) task.reset();	//終わっている。新しく頼む
	}
	if (!task) task = begin(kMergeRun, kLocalPrMerge, id, {}, Json{{"localPrId", id}, {"headSha", head_sha}});
	if (!task->wait(options_.merge_wait_ms, [] { return false; })) throw pr::RevisorWorkContinues(kContinuesText);
	const std::lock_guard lock(task->mutex);
	if (task->ending->stopped) throw pr::RevisorWorkContinues(kStoppingText);
	if (task->ending->error) throw RevisorMergeError(*task->ending->error);
}

pr::LocalPrSummary RevisorOperations::submit(const pr::SubmitLocalPrInput& input) {
	Json params{{"repository", input.repository}, {"headRef", input.head_ref}, {"title", input.title}, {"body", input.body}, {"author", input.author}};
	if (input.base_ref && !input.base_ref->empty()) params["baseRef"] = *input.base_ref;
	if (input.session_id && !input.session_id->empty()) params["sessionId"] = *input.session_id;
	if (input.fast_lane) params["fastLane"] = true;
	const auto task = begin(kSubmitRun, kLocalPrSubmit, {}, input.repository, std::move(params));
	const auto numbered = [&task] { return task->accepted && !text_of(*task->accepted, "localPrId").empty(); };
	//timed out の文は、提出の側が「できていないかを読み直す」目印になる
	if (!task->wait(options_.submit_wait_ms, numbered)) throw RevisorRequestError("Revisor local PR submission timed out", "timeout");
	const std::lock_guard lock(task->mutex);
	if (!numbered()) {
		if (task->ending->stopped) throw RevisorRequestError("Revisor local PR submission timed out: " + std::string(kStoppingText), "timeout");
		const auto& error = *task->ending->error;
		if (error.timed_out()) throw RevisorRequestError("Revisor local PR submission timed out", "timeout");
		throw RevisorRequestError(error.what(), error.status() ? "http_error" : "unreachable", error.status());
	}
	const auto& data = *task->accepted;
	pr::LocalPrSummary out;
	out.id = text_of(data, "localPrId");
	out.number = number_of(data, "number");
	out.repository = input.repository;
	out.head_ref = input.head_ref;
	out.status = text_of(data, "prStatus").empty() ? "open" : text_of(data, "prStatus");
	out.check_status = text_of(data, "checkStatus").empty() ? "queued" : text_of(data, "checkStatus");
	if (auto sha = text_of(data, "headSha"); !sha.empty()) out.head_sha = std::move(sha);
	if (auto sha = text_of(data, "baseSha"); !sha.empty()) out.base_sha = std::move(sha);
	out.session_id = input.session_id;
	out.review_lane = input.fast_lane ? "fast" : "standard";
	out.title = input.title;
	out.body = input.body;
	return out;
}

void RevisorOperations::review(const std::string& id, const std::optional<std::string>& session_id) {
	Json params{{"localPrId", id}};
	if (session_id && !session_id->empty()) params["sessionId"] = *session_id;
	const auto task = begin(kReviewRun, kLocalPrReview, id, {}, std::move(params));
	if (!task->wait(options_.submit_wait_ms, [&task] { return task->accepted.has_value(); })) {
		throw RevisorRequestError("Revisor local PR review timed out", "timeout");
	}
	const std::lock_guard lock(task->mutex);
	if (task->accepted) return;
	if (task->ending->stopped || task->ending->error->timed_out()) throw RevisorRequestError("Revisor local PR review timed out", "timeout");
	const auto& error = *task->ending->error;
	throw RevisorRequestError(error.what(), error.status() ? "http_error" : "unreachable", error.status());
}

std::shared_ptr<RevisorOperations::Task> RevisorOperations::begin(const char* kind, const RevisorOperation& operation, const std::string& local_pr_id,
	const std::string& repository, Json params) {
	const auto now = deps_.now_ms();
	auto task = std::make_shared<Task>();
	task->run = deps_.new_id();
	task->kind = kind;
	task->local_pr_id = local_pr_id;
	task->repository = repository;
	OperationLedger::Operation order;
	order.kick = deps_.new_id();
	order.run = task->run;
	order.step = kStep;
	order.deadline = now + operation.timeout_ms + options_.accept_ms;
	order.accept_by = now + options_.accept_ms;
	order.wait_ms = kRevisorWaitMs;
	deps_.ledger->open_run(task->run, kind, Json{{"localPrId", local_pr_id}, {"repository", repository}});
	order.call = deps_.ledger->next_call(task->run);
	params["ctx"] = Json{{"chain", order.run}, {"call", order.call}, {"unitLimit", operation.unit_limit}, {"waitMs", kRevisorWaitMs},
		{"deadline", ana::format_time(order.deadline)}};
	order.order = std::move(params);
	deps_.ledger->add(order);
	log("頼む run=" + task->run + " kind=" + kind + (local_pr_id.empty() ? std::string() : " local_pr=" + local_pr_id));
	launch(task, std::move(order), operation, true);
	return task;
}

void RevisorOperations::launch(const std::shared_ptr<Task>& task, OperationLedger::Operation operation, const RevisorOperation& spec, bool fresh) {
	reap();
	bool full = false;
	{
		const std::lock_guard lock(mutex_);
		full = !stopping_ && threads_.size() >= options_.max_followed;
		if (!stopping_ && !full) {
			if (task->kind == kMergeRun) merges_[task->local_pr_id] = task;
			const auto number = next_++;
			threads_.emplace(number, std::jthread([this, number, task, order = std::move(operation), spec, fresh] {
				pursue(task, order, spec, fresh);
				const std::lock_guard done(mutex_);
				finished_.push_back(number);
			}));
			return;
		}
	}
	Ending ending;
	ending.stopped = !full;
	if (full) ending.error = RevisorMergeError("Revisor is busy: too many local PR operations in progress", 503);
	settle(task, ending);
}

void RevisorOperations::reap() {
	std::vector<std::jthread> done;	//錠の外で終わりを待つ
	const std::lock_guard lock(mutex_);
	for (const auto number : std::exchange(finished_, {})) {
		const auto found = threads_.find(number);
		if (found == threads_.end()) continue;
		done.push_back(std::move(found->second));
		threads_.erase(found);
	}
	std::erase_if(merges_, [](const auto& row) { return row.second.expired(); });
}

void RevisorOperations::pursue(const std::shared_ptr<Task>& task, const OperationLedger::Operation& operation, const RevisorOperation& spec, bool fresh) {
	const FollowDeps deps{.peer = deps_.peer,
		.service_auth = deps_.service_auth,
		.auth_refused = deps_.auth_refused,
		.now_ms = deps_.now_ms,
		.advanced =
			[this, &task, &operation](const portus::ChainCall& call) {
				const auto data = call.data() ? from_portus(*call.data()) : Json::object();
				deps_.ledger->save_envelope(operation.kick, Json{{"seq", call.read_request().after_seq}, {"chainState", portus::to_string(call.state())}, {"data", data}});
				{
					const std::lock_guard lock(task->mutex);
					task->accepted = data;
					if (const auto id = text_of(data, "localPrId"); !id.empty()) task->local_pr_id = id;
				}
				task->changed.notify_all();
			},
		.stop = &stop_,
		.spec = {.operation = spec.number, .contract_version = kRevisorVersion, .unauthenticated = kRevisorUnauthenticated, .resend_absent = true}};
	auto followed = follow(operation, fresh, deps, options_.timing);
	//資格が切れていた。取り直して、同じ番号でもう一度だけ
	if (followed.end == FollowEnd::refused && followed.refused->code == kRevisorUnauthenticated) followed = follow(operation, true, deps, options_.timing);
	Ending ending;
	switch (followed.end) {
	case FollowEnd::stopped: ending.stopped = true; break;
	case FollowEnd::unknown: ending.error = RevisorMergeError("Revisor local PR result is unknown", std::nullopt, std::nullopt, true); break;
	case FollowEnd::not_accepted:
		ending.error = RevisorMergeError("Revisor did not receive the local PR request", 408, std::nullopt, false, pr::kRevisorNotReceived);
		break;
	case FollowEnd::refused: {
		const auto number = followed.refused->code;
		const auto code = code_in(kRevisorRefusals, [number](const RevisorRefusal& row) { return row.number == number; }).value_or(pr::kRevisorRefused);
		ending.error = RevisorMergeError("Revisor refused the local PR request (error " + std::to_string(number) + ")", number == kRevisorUnauthenticated ? 401 : 409,
			std::nullopt, false, code);
		break;
	}
	case FollowEnd::finished: {
		if (followed.call.data()) ending.data = from_portus(*followed.call.data());
		if (followed.call.state() == portus::ChainState::succeeded) break;
		const auto* root = followed.call.root();
		const auto kind = failure_kind(followed.call);
		const auto code = code_in(kRevisorUnitFailures, [&kind](const RevisorUnitFailure& row) { return kind == row.kind; });
		//取消・期限・再起動での中断と、公開の途中の失敗は、main に入ったかが分からない
		const bool sure = followed.call.state() == portus::ChainState::failed && kind != "interrupted" && root != nullptr && root->effect == portus::UnitEffect::none;
		if (sure || code) ending.error = RevisorMergeError("Revisor local PR operation failed: " + (kind.empty() ? "child-failed" : kind), 409, std::nullopt, false, code.value_or(pr::kRevisorRefused));
		else ending.error = RevisorMergeError("Revisor local PR result is unknown", std::nullopt, std::nullopt, true);
		break;
	}
	}
	if (!ending.stopped) deps_.ledger->finish(operation.kick, Json{{"end", ending.error ? "failed" : "succeeded"}});
	settle(task, ending);
}

void RevisorOperations::settle(const std::shared_ptr<Task>& task, const Ending& ending) {
	if (!ending.stopped) deps_.ledger->close_run(task->run);
	RevisorSettled settled;
	{
		const std::lock_guard lock(task->mutex);
		settled.waited = task->waiting > 0 && !task->left;
		settled.local_pr_id = task->local_pr_id;
		task->ending = ending;
	}
	task->changed.notify_all();
	log("終わり run=" + task->run + " end=" + (ending.stopped ? "stopped" : ending.error ? ending.error->what() : "succeeded"));
	if (ending.stopped || !deps_.settled) return;
	settled.what = task->kind == kMergeRun ? RevisorSettled::What::merge : RevisorSettled::What::review;
	settled.repository = task->repository;
	settled.number = number_of(ending.data, "number");
	settled.check_status = text_of(ending.data, "checkStatus");
	const auto merged = ending.data.is_object() ? ending.data.find("merged") : ending.data.end();
	settled.merged = (settled.what == RevisorSettled::What::merge && !ending.error) || text_of(ending.data, "prStatus") == "merged" ||
		(ending.data.is_object() && merged != ending.data.end() && merged->is_boolean() && merged->get<bool>());
	settled.end = !ending.error ? RevisorSettled::End::done : ending.error->timed_out() ? RevisorSettled::End::unknown : RevisorSettled::End::failed;
	if (ending.error) settled.failure = pr::classify_merge_failure(&*ending.error);
	try {
		deps_.settled(settled);
	} catch (const std::exception& error) {
		log("結果を渡せない run=" + task->run + ": " + error.what());
	}
}

void RevisorOperations::resume() {
	for (const auto& work : deps_.ledger->open_runs()) {
		const auto* spec = operation_of(work.kind);
		if (spec == nullptr) continue;
		const auto order = deps_.ledger->latest(work.id, kStep);
		if (!order || order->result) {
			//頼む前に落ちたか、終わりまで書いた後に落ちた
			deps_.ledger->close_run(work.id);
			continue;
		}
		auto task = std::make_shared<Task>();
		task->run = work.id;
		task->kind = work.kind;
		task->local_pr_id = text_of(work.input, "localPrId");
		task->repository = text_of(work.input, "repository");
		task->left = true;
		log("続きを受け取る run=" + work.id + " kind=" + work.kind);
		launch(task, *order, *spec, false);
	}
}

void RevisorOperations::stop() {
	stop_.stop();
	std::map<std::uint64_t, std::jthread> threads;
	{
		const std::lock_guard lock(mutex_);
		stopping_ = true;
		threads.swap(threads_);
	}
	threads.clear();	//終わりを待つ
}

} // namespace concordia::chain
