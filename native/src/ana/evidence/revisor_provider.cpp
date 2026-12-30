// Domain: ana-engine
#include "ana/evidence/revisor_provider.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <stdexcept>

namespace concordia::ana {

namespace {

constexpr std::int64_t kReadLimitMs = 15000;	//Revisor の 1 件の読取
constexpr std::int64_t kVerifyLimitMs = 120000;	//初回は履歴の全部を取る
constexpr std::int64_t kRetainMs = 3600000;
constexpr std::int64_t kContractMajor = 1;

Json field(const char* type) { return Json{{"type", type}, {"required", true}}; }
constexpr std::int64_t kLookMs = 30000;

Json fields(std::initializer_list<std::pair<const char*, const char*>> list) {
	Json out = Json::object();
	for (const auto& [name, type] : list) out[name] = field(type);
	return out;
}
Json outcome(const char* name, Json gives) { return Json{{"name", name}, {"gives", std::move(gives)}, {"touches", Json::array()}}; }
Json failure(RevisorFailure kind, bool retryable, const char* recovery) {
	return Json{{"name", std::string(name_of(kind))}, {"retryable", retryable}, {"effect", "none"}, {"recovery", recovery}};
}
Json read_action(const char* subject, const char* summary, Json needs, Json outcomes, Json errors, Json resource, std::int64_t limit_ms) {
	return Json{{"subject", subject}, {"version", "1.0.0"}, {"summary", summary}, {"needs", std::move(needs)}, {"outcomes", std::move(outcomes)},
		{"errors", std::move(errors)}, {"events", Json::array()},
		{"exec", {{"mode", "reply"}, {"effect", "read"}, {"dedupe", "durable"}, {"cancel", "none"}, {"waitMs", limit_ms}, {"timeoutMs", limit_ms},
			{"retainMs", kRetainMs}, {"maxAttempts", 3}, {"via", "relay"}, {"report", "self"}}},
		{"auth", {{"actor", "service"}, {"scopes", Json::array({subject})}, {"resource", std::move(resource)}, {"approval", "none"}}},
		{"lifecycle", {{"state", "active"}}}};
}

CallFailure refused(ErrorCode code, std::string message, bool retryable = false) {
	return {.kind = CallFailure::Kind::refused, .code = code, .retryable = retryable, .message = std::move(message), .trace = {}};
}

template <class T>
Replied<T> replied(T data, const Context& ctx, const char* operation, std::optional<std::string> subject, std::string summary, std::optional<std::string> ref = std::nullopt) {
	TraceCall call;
	call.call = ctx.call;
	call.parent_call = ctx.parent_call;
	call.from = "concordia";
	call.to = "revisor";
	call.operation = operation;
	call.subject = std::move(subject);
	call.observed = true;
	call.summary = std::move(summary);
	call.ref = std::move(ref);
	return {.data = std::move(data), .chain_state = "complete", .trace = {std::move(call)}};
}

Replied<ExecuteReply> replied(ExecuteReply reply, const Context& ctx, const char* operation, const Target& target) {
	const auto& result = reply.result;
	std::string summary = !result ? std::string(name_of(reply.snapshot.status)) : result->outcome ? *result->outcome : result->error->kind;
	auto ref = reply.snapshot.result_id;
	return replied(std::move(reply), ctx, operation, target.pin.subject, std::move(summary), std::move(ref));
}

std::string arg(const Json& args, const char* key) { return args.at(key).get<std::string>(); }

} // namespace

Json revisor_catalog_json() {
	const auto pr_failures = [] {
		return Json::array({failure(RevisorFailure::pr_not_found, false, "manual"), failure(RevisorFailure::review_mismatch, false, "reconcile"),
			failure(RevisorFailure::unavailable, true, "retry"), failure(RevisorFailure::target_mismatch, false, "correct")});
	};
	const auto pr_needs = fields({{"work", "id"}, {"pr", "id"}, {"review", "id"}});
	const auto pr_resource = Json::array({"project", "work", "pr"});
	const auto reviewed = fields({{"evidence", "id"}, {"head", "commit"}});
	const auto observed = fields({{"observed", "commit"}, {"observed-at", "time"}, {"proof", "id"}});
	const auto reason = fields({{"reason", "id"}});
	return Json{{"schema", "1.0.0"}, {"service", "revisor"}, {"revision", 1}, {"summary", "審査と公開の記録、公開先の main への反映を読む"},
		{"answers", Json::array({
			read_action("publication.main.verify", "公開した squash が登録済みの remote の対象 ref に含まれるかを、新しく取って確かめる",
				fields({{"work", "id"}, {"change", "id"}, {"pr", "id"}, {"review", "id"}, {"merge", "commit"}, {"receipt", "id"}, {"target", "id"}}),
				Json::array({outcome("absent", observed), outcome("contains", observed), outcome("exact", observed), outcome("unknown", reason)}),
				Json::array({failure(RevisorFailure::target_mismatch, false, "correct")}), Json::array({"project", "work", "target"}), kVerifyLimitMs),
			read_action("publication.state.read", "PR の公開の状態を読む (マージも push も起こさない)", pr_needs,
				//failed は終端の種別の名前なので、公開の失敗は push-failed とする
				Json::array({outcome("pending", reason), outcome("published", fields({{"merge", "commit"}, {"pushed", "commit"}, {"pushed-at", "time"}, {"receipt", "id"}})),
					outcome("push-failed", reason), outcome("unknown", reason)}),
				pr_failures(), pr_resource, kReadLimitMs),
			read_action("review.evidence.read", "PR の審査の現状と証跡の要約を読む", pr_needs,
				Json::array({outcome("blocked", reviewed), outcome("changes-required", reviewed), outcome("checking", reviewed), outcome("eligible", reviewed),
					outcome("waiting-person", reviewed)}),
				pr_failures(), pr_resource, kReadLimitMs),
		})},
		{"asks", Json::array()}, {"tells", Json::array()}, {"hears", Json::array()}, {"machines", Json::array()}};
}

RevisorProvider::RevisorProvider(RevisorProviderOptions options) : options_(std::move(options)), source_(options_.source), git_(options_.git) {
	if (!options_.now) options_.now = shared::now_ms;
	auto catalog = parse_catalog(revisor_catalog_json());
	if (!catalog) throw std::logic_error("revisor の宣言が壊れている: " + catalog.error().text());
	catalog_ = std::move(*catalog);
}

CallResult<DescribeReply> RevisorProvider::describe(const DescribeRequest& request, const CallAuth&) {
	if (request.service != catalog_.service) return std::unexpected(refused(ErrorCode::not_found, "このサービスは持っていない: " + request.service));
	if (request.wanted_rev && *request.wanted_rev != catalog_.decl_rev) return std::unexpected(refused(ErrorCode::version_unsupported, "その版の宣言は扱えない"));
	return replied(DescribeReply{catalog_.raw, catalog_.decl_rev}, request.ctx, "Describe", std::nullopt, "described");
}

std::expected<RevisorProvider::Entry*, CallFailure> RevisorProvider::find(const Context& ctx, const Target& target, const std::optional<std::string>& execution) {
	const auto found = std::ranges::find_if(entries_, [&](const Entry& e) { return e.tenant == ctx.tenant && e.project == ctx.project && e.target == target; });
	if (found == entries_.end()) return std::unexpected(refused(ErrorCode::not_found, "受付の記録が無い (再起動で消えた分も含む)"));
	if (execution && *execution != found->reply.snapshot.execution) return std::unexpected(refused(ErrorCode::precondition_failed, "execution が受付の記録と違う"));
	return &*found;
}

//受け付けて走行中の記録を作る。既に受け付けた試行なら、その記録を返す
std::expected<RevisorProvider::Admission, CallFailure> RevisorProvider::admit(const ExecuteRequest& request, const Action& action) {
	const auto now = options_.now();
	std::erase_if(entries_, [now](const Entry& e) { return e.reply.result && e.reply.result->finished_at + kRetainMs < now; });

	const Entry* last = nullptr;	//同じ論理効果の最後の試行
	for (auto& entry : entries_) {
		if (entry.tenant != request.ctx.tenant || entry.project != request.ctx.project) continue;
		const bool same_effect = entry.idem == request.idem;
		if (entry.target.kick == request.target.kick) {
			if (same_effect && entry.input_hash == request.input_hash && entry.target == request.target) return Admission{&entry, false};
			return std::unexpected(refused(ErrorCode::idem_conflict, "同じ kick で内容が違う"));
		}
		if (!same_effect) continue;
		if (entry.input_hash != request.input_hash) return std::unexpected(refused(ErrorCode::idem_conflict, "同じ idem で内容が違う"));
		//未受付と見て出し直された kick の元が、実は受け付けられていた
		if (entry.target.attempt == request.target.attempt && request.previous_kick == entry.target.kick) return Admission{&entry, false};
		last = &entry;
	}
	if (last != nullptr) {
		if (last->target.attempt == request.target.attempt) return std::unexpected(refused(ErrorCode::idem_conflict, "同じ試行を別の kick が受け付け済み"));
		const auto& result = last->reply.result;
		const bool may_retry = result && result->error && result->error->retryable && request.target.attempt == last->target.attempt + 1 &&
			request.previous_kick == last->target.kick && request.target.attempt <= action.exec.max_attempts;
		if (!may_retry) return std::unexpected(refused(ErrorCode::precondition_failed, "前の試行が再試行できる失敗でない"));
	}
	if (now > request.accept_by || now >= request.deadline) return std::unexpected(refused(ErrorCode::expired, "受付の期限を過ぎている"));

	Entry entry{request.ctx.tenant, request.ctx.project, request.idem, request.input_hash, request.target, {}};
	//再起動をまたいでも別の実行に同じ ID を付けないよう、kick から決める
	entry.reply.snapshot.execution = "execution-" + lapilli::crypto::sha256_hex(entry.tenant + "/" + entry.project + "/" + request.target.kick);
	entry.reply.snapshot.status = ExecStatus::running;
	entry.reply.snapshot.observed_at = now;
	entries_.push_back(std::move(entry));
	return Admission{&entries_.back(), true};
}

CallResult<ExecuteReply> RevisorProvider::execute(const ExecuteRequest& request, const CallAuth&) {
	const Pin& pin = request.target.pin;
	const Action* action = catalog_.action(pin.subject);
	if (pin.contract_version != kContractMajor) return std::unexpected(refused(ErrorCode::version_unsupported, "扱えない契約の版"));
	if (pin.service != catalog_.service || action == nullptr) return std::unexpected(refused(ErrorCode::not_found, "この主題は持っていない: " + pin.subject));
	if (pin.version != action->version || pin.revision != catalog_.revision || pin.decl_rev != catalog_.decl_rev) {
		return std::unexpected(refused(ErrorCode::pin_mismatch, "固定した宣言と稼働中の宣言が違う"));
	}
	if (const auto error = check_values(action->needs, request.args, "args")) return std::unexpected(refused(ErrorCode::invalid_argument, error->text()));
	if (request.approval_id) return std::unexpected(refused(ErrorCode::invalid_argument, "この主題は承認を取らない"));
	if (request.wait_ms < 1 || request.wait_ms > action->exec.wait_ms) return std::unexpected(refused(ErrorCode::invalid_argument, "waitMs が宣言の範囲に無い"));

	Entry* entry = nullptr;
	{
		std::lock_guard lock(mutex_);
		const auto admitted = admit(request, *action);
		if (!admitted) return std::unexpected(admitted.error());
		entry = admitted->entry;
		if (!admitted->fresh) return replied(entry->reply, request.ctx, "Execute", request.target);
	}

	//読む間は鍵を持たない。走行中の記録は消えないので entry は生きている
	std::optional<Answer> answered;
	try {
		answered = answer(request, std::max<std::int64_t>(1, std::min(request.wait_ms, request.deadline - options_.now())));
	} catch (const std::exception&) {
		//証跡を渡せなかったときも、成功の結論だけを残さない (共通の理由 interrupted になる)
	}

	std::lock_guard lock(mutex_);
	Snapshot& snapshot = entry->reply.snapshot;
	Result result;
	result.id = "result-" + lapilli::crypto::sha256_hex(snapshot.execution);
	result.kick = request.target.kick;
	result.attempt = request.target.attempt;
	result.started_at = snapshot.observed_at;
	result.finished_at = std::max(options_.now(), result.started_at);
	if (!answered || !*answered) {
		const auto kind = std::string(answered ? name_of(answered->error()) : "interrupted");
		const Failure* declared = action->failure(kind);
		result.status = ExecStatus::failed;
		result.error = Problem{kind, declared != nullptr && declared->retryable, std::nullopt};
	} else {
		result.status = ExecStatus::succeeded;
		result.outcome = std::move((*answered)->outcome);
		result.refs = std::move((*answered)->refs);
	}
	snapshot.status = result.status;
	snapshot.seq += 1;
	snapshot.observed_at = result.finished_at;
	snapshot.result_id = result.id;
	entry->reply.result = std::move(result);
	return replied(entry->reply, request.ctx, "Execute", request.target);
}

CallResult<Snapshot> RevisorProvider::get_status(const GetStatusRequest& request, const CallAuth&) {
	std::lock_guard lock(mutex_);
	const auto entry = find(request.ctx, request.target, request.execution);
	if (!entry) return std::unexpected(entry.error());
	const Snapshot& snapshot = (*entry)->reply.snapshot;
	if (request.min_seq && snapshot.seq < *request.min_seq) return std::unexpected(refused(ErrorCode::not_ready, "まだその seq に達していない", true));
	return replied(snapshot, request.ctx, "GetStatus", request.target.pin.subject, std::string(name_of(snapshot.status)));
}

CallResult<ExecuteReply> RevisorProvider::get_result(const GetResultRequest& request, const CallAuth&) {
	std::lock_guard lock(mutex_);
	const auto entry = find(request.ctx, request.target, request.execution);
	if (!entry) return std::unexpected(entry.error());
	const ExecuteReply& reply = (*entry)->reply;
	if (!reply.result) return std::unexpected(refused(ErrorCode::not_ready, "まだ終わっていない", true));
	if (request.result_id && *request.result_id != reply.result->id) return std::unexpected(refused(ErrorCode::precondition_failed, "resultId が確定した結果と違う"));
	return replied(reply, request.ctx, "GetResult", request.target);
}

CallResult<CancelReply> RevisorProvider::cancel(const CancelRequest&, const CallAuth&) {
	return std::unexpected(refused(ErrorCode::cancel_unsupported, "その場で終わる読取なので取り消せない"));
}

void RevisorProvider::look(const std::string& work, const std::string& pr, const std::string& review) {
	const auto remote = options_.target_of(work);
	if (!remote) return;
	const auto state = read_publication_state(*remote, Json{{"work", work}, {"pr", pr}, {"review", review}}, kLookMs);
	if (!state || state->outcome != "published") return;	//読めた所は渡してある
	(void)verify_main(*remote, Json{{"work", work}, {"target", remote->target.target_id}, {"merge", state->refs.at("merge")}, {"receipt", state->refs.at("receipt")}}, kLookMs);
}

RevisorProvider::Answer RevisorProvider::answer(const ExecuteRequest& request, std::int64_t limit_ms) {
	const Json& args = request.args;
	const auto remote = options_.target_of(arg(args, "work"));
	if (!remote) return std::unexpected(RevisorFailure::target_mismatch);
	const auto& subject = request.target.pin.subject;
	if (subject == "review.evidence.read") return read_review_evidence(*remote, args, limit_ms);
	if (subject == "publication.state.read") return read_publication_state(*remote, args, limit_ms);
	return verify_main(*remote, args, limit_ms);
}

template <class T>
void RevisorProvider::emit(const RegisteredRemote& remote, const Json& args, std::optional<T> PublicationBundle::*section, const T& value) const {
	if (!options_.on_evidence) return;
	PublicationBundle part;
	part.work_id = arg(args, "work");
	part.target = remote.target;
	part.*section = value;
	options_.on_evidence(part.work_id, to_json(part));
}

RevisorProvider::Answer RevisorProvider::read_review_evidence(const RegisteredRemote& remote, const Json& args, std::int64_t limit_ms) {
	const auto pr = source_.pull_request(arg(args, "pr"), limit_ms);
	if (!pr) return std::unexpected(pr.error());
	const auto reading = read_review(*pr, remote.target, arg(args, "review"));
	if (!reading) return std::unexpected(reading.error());
	const auto id = "evidence-" + lapilli::crypto::sha256_hex(lapilli::json::stringify(reading->record));
	if (reading->evidence) emit(remote, args, &PublicationBundle::review, *reading->evidence);
	if (options_.on_record) options_.on_record(id, reading->record);
	return Conclusion{std::string(name_of(reading->state)), Json{{"evidence", id}, {"head", reading->head_sha}}};
}

RevisorProvider::Answer RevisorProvider::read_publication_state(const RegisteredRemote& remote, const Json& args, std::int64_t limit_ms) {
	const auto pr = source_.pull_request(arg(args, "pr"), limit_ms);
	if (!pr) return std::unexpected(pr.error());
	const auto reading = read_publication(*pr, remote.target, arg(args, "review"));
	if (!reading) return std::unexpected(reading.error());
	const auto& e = reading->evidence;
	emit(remote, args, &PublicationBundle::publication, e);
	if (e.push_state != PushState::published) {
		return Conclusion{e.push_state == PushState::failed ? "push-failed" : std::string(name_of(e.push_state)), Json{{"reason", e.reason}}};
	}
	if (!e.merge_commit_sha || !e.pushed_sha || !e.pushed_at || !e.publication_id) {
		return Conclusion{"unknown", Json{{"reason", e.reason.empty() ? "publication-receipt-missing" : e.reason}}};
	}
	return Conclusion{"published",
		Json{{"merge", *e.merge_commit_sha}, {"pushed", *e.pushed_sha}, {"pushed-at", format_time(*e.pushed_at)}, {"receipt", *e.publication_id}}};
}

RevisorProvider::Answer RevisorProvider::verify_main(const RegisteredRemote& remote, const Json& args, std::int64_t limit_ms) {
	if (arg(args, "target") != remote.target.target_id) return std::unexpected(RevisorFailure::target_mismatch);
	const auto reading = git_.observe(remote, arg(args, "merge"), arg(args, "receipt"), std::chrono::milliseconds(limit_ms));
	const auto& o = reading.observation;
	emit(remote, args, &PublicationBundle::remote, o);
	if (options_.on_record) options_.on_record(o.proof, reading.record);
	if (o.relation == Relation::unknown) return Conclusion{"unknown", Json{{"reason", reading.reason}}};
	return Conclusion{std::string(name_of(o.relation)), Json{{"observed", *o.tip_sha}, {"observed-at", format_time(o.verified_at)}, {"proof", o.proof}}};
}

} // namespace concordia::ana
