// Domain: ana-engine
#include "ana/evidence/revisor_source.hpp"

#include "ana/evidence/completion.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/http/client.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>

namespace concordia::ana {

namespace {

const Json kNull = nullptr;

const Json& member(const Json& value, const char* key) {
	if (!value.is_object()) return kNull;
	const auto found = value.find(key);
	return found == value.end() ? kNull : *found;
}
std::string text(const Json& value, const char* key) {
	const Json& found = member(value, key);
	return found.is_string() ? found.get<std::string>() : std::string();
}
std::optional<std::string> commit(const Json& value, const char* key) {
	auto sha = lapilli::text::ascii_lower(text(value, key));
	return is_commit(sha) ? std::optional(std::move(sha)) : std::nullopt;
}
std::string digest(std::string_view data) { return lapilli::crypto::sha256_hex(data); }

//一覧の文は自由文なので、ID には短いダイジェストを使い、元の名前は record の側に残す
std::string item_id(const std::string& prefix, const std::string& label) { return prefix + "-" + digest(label).substr(0, 16); }

Verdict check_verdict(const std::string& status) {
	if (status == "passed") return Verdict::passed;
	if (status == "skipped" || status == "disabled") return Verdict::not_applicable;
	return Verdict::failed;	//failed / error / findings / blocked。知らない値も合格にしない
}

//審査計画がこの段を走らせないと決めたか
bool planned_out(const Json& pr, const char* stage) {
	const Json& stages = member(member(pr, "reviewPlan"), "stages");
	return stages.is_array() && std::ranges::any_of(stages, [stage](const Json& item) { return text(item, "id") == stage && member(item, "run") == Json(false); });
}

//審査の試行の ID。いまの HEAD のものだけを審査版として認める
std::string review_revision(const Json& pr) {
	const Json& report = member(pr, "reviewReport");
	const auto attempt = text(report, "attemptId");
	return is_id(attempt) && commit(report, "headSha") && commit(report, "headSha") == commit(pr, "headSha") ? attempt : std::string();
}

std::string final_status(const Json& pr) {
	const Json& entries = member(member(pr, "reviewReport"), "entries");
	if (!entries.is_array()) return {};
	const auto found = std::ranges::find_if(entries, [](const Json& entry) { return text(entry, "id") == "final"; });
	return found == entries.end() ? std::string() : text(*found, "status");
}

//Revisor の盤面の判定 (decision.state) を結論に写す
ReviewState review_state(const Json& pr) {
	const auto state = text(member(pr, "decision"), "state");
	if (state == "in_review") return ReviewState::checking;
	if (state == "auto_ok") return ReviewState::eligible;
	if (state == "needs_human") return ReviewState::waiting_person;
	//checkStatus の failed は審査の仕組みの側の失敗で、コードの不合格ではない
	if (state == "failed") return text(pr, "checkStatus") == "failed" ? ReviewState::blocked : ReviewState::changes_required;
	if (state == "merged") return member(pr, "bypassMerge").is_null() && final_status(pr) == "passed" ? ReviewState::eligible : ReviewState::blocked;
	return ReviewState::blocked;
}

class Items {
public:
	explicit Items(std::string revision) : revision_(std::move(revision)) {}
	void add(const char* category, std::string name, const std::string& label, Verdict verdict, bool required = true) {
		labels[name] = lapilli::text::js_slice(label, 0, 200);
		//個々の結果に ID は無い。試行の ID が、Revisor の側で根拠を引く手掛かりになる
		list.push_back({category, std::move(name), required, verdict, revision_, revision_});
	}
	std::vector<ReviewItem> list;
	Json labels = Json::object();

private:
	std::string revision_;
};

Items read_items(const Json& pr, const std::string& revision) {
	Items items(revision);
	if (const Json& ci = member(pr, "ci"); ci.is_array()) {
		for (const auto& check : ci) {
			const auto name = text(check, "name");
			items.add("check", item_id("ci", name), name, check_verdict(text(check, "status")));
		}
	}
	//結果が無い段は、計画の根拠があるときだけ適用外にする
	const auto stage = [&pr](const Json& result, const char* id, Verdict verdict) {
		return !result.is_null() ? verdict : planned_out(pr, id) ? Verdict::not_applicable : Verdict::pending;
	};
	const Json& security = member(pr, "security");
	const Json& gate = member(pr, "anatomiaGate");
	const Json& leaks = member(member(pr, "leakage"), "totalFindings");
	items.add("check", "security-scan", "脆弱性診断", stage(security, "security_review", check_verdict(text(security, "status"))));
	items.add("check", "anatomia-gate", "Anatomia のゲート", stage(gate, "anatomia_code_analysis", check_verdict(text(gate, "status"))));
	items.add("check", "leakage-scan", "情報流出の検査", stage(leaks, "leakage_scan", leaks == 0 ? Verdict::passed : Verdict::failed));

	const auto final = final_status(pr);
	items.add("review", "review-final", "審査の結論", final == "passed" ? Verdict::passed : final.empty() ? Verdict::pending : Verdict::failed);

	const bool merged = text(pr, "status") == "merged";
	const Json& auto_merged = member(member(pr, "autoMerge"), "merged");
	const bool merged_by_rule = auto_merged.is_boolean() && auto_merged.get<bool>();
	if (const Json& needed = member(member(pr, "runtimeVerification"), "required"); needed.is_boolean() && needed.get<bool>()) {
		const Json& given = member(pr, "externalVerification");
		const bool current = commit(given, "headSha") && commit(given, "headSha") == commit(pr, "headSha");
		const auto decision = text(given, "decision");
		const Verdict verdict = !current || decision.empty() ? Verdict::pending : decision == "accept" ? Verdict::approved : Verdict::denied;
		//自動マージを Revisor が認めたなら、この確認は必須の条件ではなかったか満たされている
		items.add("approval", "runtime-verification", "人による動作確認", verdict, !merged_by_rule);
	}
	//人の操作によるマージは、誰が何を根拠に許可したかを Revisor が返さない
	if (merged && !merged_by_rule) items.add("approval", "manual-merge", "人の操作によるマージの許可", Verdict::pending);

	if (const Json& blockers = member(member(pr, "decision"), "blockers"); blockers.is_array()) {
		for (const auto& blocker : blockers) {
			if (blocker.is_string()) items.add("blocker", item_id("blocker", blocker.get<std::string>()), blocker.get<std::string>(), Verdict::open);
		}
	}
	if (!member(pr, "bypassMerge").is_null()) items.add("blocker", std::string(kBypassMergeItem), "審査を迂回したマージ", Verdict::open);
	return items;
}

std::optional<RevisorFailure> check_subject(const Json& pr, const PublicationTarget& target, const std::string& review_id) {
	if (!is_id(text(pr, "id")) || !commit(pr, "headSha") || !member(pr, "decision").is_object()) return RevisorFailure::unavailable;
	//GitHub の owner/name は大文字小文字を区別しない
	if (lapilli::text::ascii_lower(text(pr, "repository")) != lapilli::text::ascii_lower(target.repo) || "refs/heads/" + text(pr, "baseRef") != target.remote_ref) {
		return RevisorFailure::target_mismatch;
	}
	if (review_revision(pr) != review_id) return RevisorFailure::review_mismatch;
	return std::nullopt;
}

} // namespace

std::string_view name_of(RevisorFailure value) {
	switch (value) {
	case RevisorFailure::unavailable: return "revisor-unavailable";
	case RevisorFailure::pr_not_found: return "pr-not-found";
	case RevisorFailure::target_mismatch: return "target-mismatch";
	case RevisorFailure::review_mismatch: return "review-mismatch";
	}
	return "?";
}
std::string_view name_of(ReviewState value) {
	switch (value) {
	case ReviewState::checking: return "checking";
	case ReviewState::changes_required: return "changes-required";
	case ReviewState::waiting_person: return "waiting-person";
	case ReviewState::eligible: return "eligible";
	case ReviewState::blocked: return "blocked";
	}
	return "?";
}

std::expected<ReviewReading, RevisorFailure> read_review(const Json& pr, const PublicationTarget& target, const std::string& review_id) {
	if (const auto failure = check_subject(pr, target, review_id)) return std::unexpected(*failure);
	ReviewReading out;
	out.state = review_state(pr);
	out.head_sha = *commit(pr, "headSha");
	//取り込みの直前に squash へ掛ける最終検査は、Revisor の記録に結果が残らない
	out.missing.push_back("final-scan");
	const auto reviewed = commit(pr, "reviewedHeadSha");
	const Json& plan = member(pr, "reviewPlan");
	if (!reviewed) out.missing.push_back("reviewed-head");
	if (!plan.is_object()) out.missing.push_back("review-plan");

	Items items = read_items(pr, review_id);
	if (reviewed && plan.is_object()) {
		ReviewEvidence evidence;
		evidence.pr_id = text(pr, "id");
		evidence.review_revision = review_id;
		evidence.submitted_head_sha = out.head_sha;
		evidence.reviewed_head_sha = *reviewed;
		//計画に ID が無いので、返ってきた計画そのもののダイジェストで指す
		evidence.plan_ref = "plan-" + digest(lapilli::json::stringify(plan));
		evidence.items = std::move(items.list);
		evidence.items_complete = false;	//final-scan が読めない
		out.evidence = std::move(evidence);
	}
	out.record = Json{{"prId", text(pr, "id")}, {"reviewRevision", review_id}, {"headSha", out.head_sha}, {"state", std::string(name_of(out.state))},
		{"labels", std::move(items.labels)}, {"missing", out.missing}};
	if (out.evidence) {
		Json verdicts = Json::object();
		for (const auto& item : out.evidence->items) verdicts[item.name] = std::string(name_of(item.verdict));
		out.record["verdicts"] = std::move(verdicts);
		out.record["reviewedHeadSha"] = out.evidence->reviewed_head_sha;
		out.record["planRef"] = out.evidence->plan_ref;
	}
	return out;
}

std::expected<PublicationReading, RevisorFailure> read_publication(const Json& pr, const PublicationTarget& target, const std::string& review_id) {
	if (const auto failure = check_subject(pr, target, review_id)) return std::unexpected(*failure);
	PublicationReading out;
	auto& e = out.evidence;
	e.pr_id = text(pr, "id");
	const auto status = text(pr, "status");
	const auto publication = text(pr, "publication");
	const auto settle = [&e](PushState state, const char* reason) {
		e.push_state = state;
		e.reason = reason;
	};
	if (status == "open") {
		//mergeError には push 以外の失敗も入るので、公開の失敗とは決めない
		settle(PushState::pending, text(pr, "mergeError").empty() ? "not-merged" : "merge-error");
		return out;
	}
	if (status == "closed") {
		settle(PushState::failed, "pr-closed");
		return out;
	}
	if (status != "merged") {
		settle(PushState::unknown, "status-unknown");
		return out;
	}
	e.merge_commit_sha = commit(pr, "mergeCommitSha");
	out.merged_at = parse_time(text(pr, "mergedAt"));
	if (publication == "deferred") {
		settle(PushState::pending, "publication-deferred");
	} else if (publication == "published") {
		settle(PushState::published, "");
		e.pushed_at = parse_time(text(pr, "publishedAt"));
		//提出時の base がそのまま返った: 新しい squash は無い
		if (e.merge_commit_sha && e.merge_commit_sha == commit(pr, "baseSha")) e.reason = "empty-merge";
	} else {
		settle(PushState::unknown, "publication-not-recorded");
	}
	if (!e.merge_commit_sha) out.missing.push_back("merge-commit");
	if (e.push_state == PushState::published && !e.pushed_at) out.missing.push_back("pushed-at");
	for (const char* name : {"publication-receipt", "pushed-sha", "integration-base", "merge-parent"}) out.missing.push_back(name);
	return out;
}

std::expected<Json, RevisorFailure> RevisorSource::pull_request(const std::string& pr_id, std::int64_t timeout_ms) const {
	try {
		lapilli::http::ClientRequest request;
		request.method = "GET";
		request.url = options_.base_url() + "/v1/local-prs/" + lapilli::url::encode_uri_component(pr_id);
		request.redirect = lapilli::http::RedirectMode::error;
		request.timeout = std::chrono::milliseconds(timeout_ms);
		request.connect_timeout = request.timeout;
		request.user_agent = "concordia";
		request.max_body = 64u << 20;
		lapilli::http::set_header(request.headers, "x-concordia-actor", "concordia");
		const auto response = options_.fetch ? options_.fetch(request) : lapilli::http::fetch(request);
		if (response.status == 404) return std::unexpected(RevisorFailure::pr_not_found);
		if (!response.ok()) return std::unexpected(RevisorFailure::unavailable);
		const Json body = response.json();
		const Json& pr = member(body, "pullRequest");
		if (text(pr, "id") != pr_id) return std::unexpected(RevisorFailure::unavailable);
		return pr;
	} catch (const std::exception&) {
		return std::unexpected(RevisorFailure::unavailable);
	}
}

} // namespace concordia::ana
