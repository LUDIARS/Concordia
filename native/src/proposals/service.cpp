// Domain: governance
#include "proposals/service.hpp"

#include <lapilli/text.hpp>

namespace concordia::proposals {

namespace {

constexpr std::size_t kReasonMax = 1000;

std::string failure_text(const std::string& raw) {
	const auto text = lapilli::text::js_trim(raw);
	return text.empty() ? "commander launch failed" : lapilli::text::js_slice(text, 0, kReasonMax);
}

} // namespace

std::string task_origin(const std::string& proposal_id) { return "launch-proposal:" + proposal_id; }

Created Service::create(const Draft& draft) {
	auto created = create_or_find(store_, clock_, draft, ports_.expire_days ? ports_.expire_days() : expire_days(std::nullopt));
	if (created.created) changed();
	return created;
}

//人が承認した印 (nexus-cc-intake 第 10 章)。元に戻せない操作などを名指しした承認ではないので、範囲は other
federation::TaskApproval approval_of(const Json& proposal, const RunRequest& request, const std::string& approved_by, const std::optional<std::string>& card_id) {
	federation::TaskApproval out;
	out.card_id = card_id.value_or("launch-proposal:" + proposal.at("id").get<std::string>());
	out.answer = request.note ? lapilli::text::js_slice(*request.note, 0, static_cast<long long>(federation::kApprovalAnswerMax)) : "この提案を実行する";
	out.approved_by = lapilli::text::js_slice(approved_by, 0, 200);
	out.approved_at = proposal.at("updated_at").get<std::int64_t>();
	return out;
}

std::string Service::submit(const Json& proposal, const RunRequest& request, const std::string& approved_by) const {
	const auto project = org::text_of(proposal, "project").value_or("");
	//台帳はプロジェクトごとにランナーへ配るので、決まっていない提案は積めない
	if (project.empty()) throw std::runtime_error("the proposal has no project; the federation task ledger needs one");
	const auto code = ports_.project_code ? ports_.project_code(project) : std::nullopt;
	if (!code) throw std::runtime_error("project " + project + " is not registered");
	if (!ports_.submit) throw std::runtime_error("the federation task ledger is not available");
	const auto source_key = proposal.at("source_key").get<std::string>();
	federation::SubmitTaskInput input;
	input.project = *code;
	input.provider = request.commander == "neon" ? "agy" : "claude";
	input.brief = commander_prompt(request.stages, proposal);	//持ち主が本文を見て実行を押したので、外から来た文とは扱わない
	if (ports_.data_class) input.data_class = ports_.data_class(source_key).value_or(input.data_class);
	input.origin = task_origin(proposal.at("id").get<std::string>());
	input.approval = approval_of(proposal, request, approved_by, ports_.card_id ? ports_.card_id(proposal.at("kind").get<std::string>(), source_key) : std::nullopt);
	return ports_.submit(input);
}

RunOutcome Service::run(const std::string& id, const Json& body, OwnerProof proof, const std::string& issued_by) {
	const auto request = normalize_run(body);
	if (const auto site = site_of_target(request.target)) {
		//拠点を名指しする実行先は写していない (台帳がランナーを選ぶ)。TS 版の連合が無いときと同じ答え
		throw ProposalError(409, Json{{"error", "launch_proposal_site_target_unavailable"}, {"site_id", *site}, {"reason", "federation_unavailable"},
									  {"message", "site target " + *site + " is unavailable (federation_unavailable)"}});
	}
	RunOutcome out;
	{
		const std::lock_guard lock(run_mutex_);
		//受け手が読めない長さなら、承認を使う前に断る
		if (auto row = find_proposal(store_, id); row && run_transition(row->at("state").get<std::string>()) == RunTransition::launch) {
			(*row)["run_note"] = request.note ? Json(*request.note) : Json(nullptr);
			const auto length = lapilli::text::js_length(commander_prompt(request.stages, *row));
			if (length > federation::kBriefMaxChars) {
				throw ProposalError(400, Json{{"error", "launch_brief_too_long"}, {"length", length}, {"limit", federation::kBriefMaxChars},
											  {"message", "依頼の本文と追加の指示が長すぎて、受け手へ渡せません。追加の指示を短くするか、依頼を分けてください。"}});
			}
		}
		auto approval = approve(store_, clock_, id, request, proof, issued_by);
		out.proposal = std::move(approval.proposal);
		out.replayed = approval.kind != Approval::Kind::launch;
		if (out.replayed) {
			out.launched = out.proposal.at("state") == Json("launched");
			if (!out.launched) out.error = org::text_of(out.proposal, "launch_error").value_or(approval.kind == Approval::Kind::replay_failed ? "commander launch failed" : "launch_failed");
			return out;
		}
		try {
			const auto task_id = submit(out.proposal, request, proof == OwnerProof::admin_token ? federation::kAdminTokenActor : issued_by);
			out.task_id = task_id;
			out.launched = true;
			out.proposal = mark_launched(store_, clock_.now_ms(), id, std::string(kFederationPrefix) + task_id);
		} catch (const std::exception& error) {
			//積めた後に書けなかったのは DB の失敗。もう一度積まないよう approved のまま残す
			if (out.launched) throw;
			out.error = failure_text(error.what());
			out.proposal = mark_launch_failed(store_, clock_.now_ms(), id, out.error);
		}
	}
	changed();
	return out;
}

Json Service::dismiss(const std::string& id, const Json* reason) {
	auto row = proposals::dismiss(store_, clock_.now_ms(), id, normalize_text("reason", reason, kReasonMax));
	changed();
	return row;
}

bool Service::withdraw(const std::string& id, const std::string& reason) {
	{
		const std::lock_guard lock(run_mutex_);	//実行の途中には割り込まない
		if (!proposals::withdraw(store_, clock_.now_ms(), id, lapilli::text::js_slice(reason, 0, kReasonMax))) return false;
	}
	changed();
	return true;
}

std::int64_t Service::recover() {
	std::int64_t count = 0;
	{
		const std::lock_guard lock(run_mutex_);
		ListQuery query;
		query.state = "approved";
		query.limit = 500;
		for (const auto& row : list_proposals(store_, query)) {
			const auto id = row.at("id").get<std::string>();
			if (const auto task = ports_.find_task ? ports_.find_task(task_origin(id)) : std::nullopt) mark_launched(store_, clock_.now_ms(), id, std::string(kFederationPrefix) + *task);
			else mark_launch_failed(store_, clock_.now_ms(), id, "台帳にこの提案の作業がありません (積む前に Concordia が止まったなど)。もう一度実行できます。");
			++count;
		}
	}
	if (count > 0) changed();
	return count;
}

std::int64_t Service::expire() {
	const auto count = expire_pending(store_, clock_.now_ms());
	if (count > 0) changed();
	return count;
}

void Service::changed() const {
	if (!ports_.changed) return;
	try {
		ports_.changed();
	} catch (const std::exception&) {
		//カードが合わせられなくても、書いた提案は残す (次の見回りで揃う)
	}
}

Receipt Once::run(const std::string& endpoint, const std::string& request_id, const std::function<Result()>& execute) {
	const auto unavailable = [] { return ProposalError(503, Json{{"error", "owner_entry_receipts_unavailable"}}); };
	const std::lock_guard lock(mutex_);
	std::optional<Receipt> kept;
	try {
		kept = find_receipt(service_.store(), endpoint, request_id);
	} catch (const std::exception&) {
		throw unavailable();
	}
	if (kept) return *kept;
	auto result = execute();
	if (!result.keep) return result.receipt;
	try {
		save_receipt(service_.store(), service_.clock().now_ms(), endpoint, request_id, result.receipt);
	} catch (const std::exception&) {
		throw unavailable();
	}
	return result.receipt;
}

Json launch_targets() {
	return Json::array({Json{{"target", std::string(kLocalTarget)}, {"kind", "hq-pc"}, {"label", "連合のタスク台帳 (Nexus が受け取る)"}, {"site_id", nullptr}, {"selectable", true}, {"reason", nullptr}}});
}

} // namespace concordia::proposals
