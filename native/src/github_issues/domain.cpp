// Domain: github-issue-workflow
#include "github_issues/domain.hpp"

#include "shared/repo_origin.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::github_issues {

using lapilli::text::ascii_lower;
using lapilli::text::js_trim;

namespace {

constexpr double kMaxSafeInteger = 9007199254740991.0;

const Json* member(const Json& value, const char* key) {
	if (!value.is_object()) return nullptr;
	const auto it = value.find(key);
	return it == value.end() ? nullptr : &*it;
}

std::string text_at(const Json* value, const char* key) {
	const auto* found = value ? member(*value, key) : nullptr;
	return found && found->is_string() ? found->get<std::string>() : std::string();
}

bool is_truthy(const Json& value) {
	if (value.is_null() || value == false || value == "") return false;
	return !value.is_number() || value.get<double>() != 0;
}

std::string repo_key(std::string_view origin) { return ascii_lower(shared::normalize_repo_origin(origin)); }

template <class T>
Json or_null(const std::optional<T>& value) {
	return value ? Json(*value) : Json(nullptr);
}

Transition mark(const char* status, std::optional<std::string> detail, const char* notify = "") { return {Transition::Kind::mark, status, std::move(detail), std::nullopt, notify}; }

} // namespace

bool is_status(std::string_view status) { return std::find(kStatuses.begin(), kStatuses.end(), status) != kStatuses.end(); }
bool is_terminal(std::string_view status) { return status == "published" || status == "skipped" || status == "failed"; }

Json to_json(const Run& run) {
	return Json{{"id", run.id}, {"repo_origin", run.repo_origin}, {"issue_number", run.issue_number}, {"issue_title", run.issue_title}, {"issue_url", run.issue_url},
		{"label", run.label}, {"actor", run.actor}, {"project_code", or_null(run.project_code)}, {"repo_path", run.repo_path}, {"branch", run.branch}, {"status", run.status},
		{"delegation_run_id", or_null(run.delegation_run_id)}, {"local_pr_id", or_null(run.local_pr_id)}, {"github_pr_url", or_null(run.github_pr_url)}, {"detail", or_null(run.detail)},
		{"created_at", run.created_at}, {"updated_at", run.updated_at}, {"issue_author", run.issue_author}, {"issue_body_sha256", or_null(run.issue_body_sha256)}};
}

std::optional<std::string> claimed_repository(const Json& payload) {
	auto name = text_at(member(payload, "repository"), "full_name");
	return name.empty() ? std::nullopt : std::optional(std::move(name));
}

//GitHub はラベルの大文字と小文字を分けて持つが、取り違え (cc / Cc) で黙って始まらない方が困る
bool same_label(std::string_view a, std::string_view b) { return ascii_lower(js_trim(a)) == ascii_lower(js_trim(b)); }

Classification classify_event(const std::string& event, const Json& payload, const std::string& label) {
	const auto ignored = [](const char* reason) { return Classification{std::nullopt, reason}; };
	if (event != "issues") return ignored("not_issue_event");
	if (!payload.is_object()) return ignored("malformed");
	const auto action = text_at(&payload, "action");
	if (action != "labeled" && action != "opened" && action != "reopened") return ignored("other_action");
	const auto* issue = member(payload, "issue");
	if (!issue || !issue->is_object()) return ignored("malformed");
	//GitHub では PR も Issue。PR に付いたラベルでは始めない
	if (const auto* pull = member(*issue, "pull_request"); pull && is_truthy(*pull)) return ignored("pull_request");
	const auto* number = member(*issue, "number");
	const auto repo = claimed_repository(payload);	//secret を選んだのと同じ値を見る
	const double value = number && number->is_number() ? number->get<double>() : 0.5;
	if (value != std::floor(value) || std::fabs(value) > kMaxSafeInteger || !repo) return ignored("malformed");
	//labeled は今付いた 1 枚、opened・reopened は付いている全部を見る
	std::vector<std::string> attached;
	if (action == "labeled") {
		attached.push_back(text_at(member(payload, "label"), "name"));
	} else if (const auto* labels = member(*issue, "labels"); labels && labels->is_array()) {
		for (const auto& entry : *labels) attached.push_back(entry.is_string() ? entry.get<std::string>() : text_at(&entry, "name"));
	}
	const auto matched = std::find_if(attached.begin(), attached.end(), [&](const auto& name) { return !name.empty() && same_label(name, label); });
	if (matched == attached.end()) return ignored("label_absent");
	//始めた人はイベントを起こした sender。起票した人で代えると、第三者の再開を本人の操作と取り違える
	const auto actor = text_at(member(payload, "sender"), "login");
	if (actor.empty()) return ignored("malformed");
	return {Trigger{*repo, static_cast<std::int64_t>(value), text_at(issue, "title"), text_at(issue, "body"), text_at(issue, "html_url"), *matched, actor, text_at(member(*issue, "user"), "login")}, ""};
}

std::string branch_name(std::int64_t issue_number, const std::string& title) {
	std::string slug;
	for (const char c : ascii_lower(title)) {
		const bool kept = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
		if (kept) slug += c;
		else if (!slug.empty() && slug.back() != '-') slug += '-';
	}
	slug = slug.substr(0, 40);
	while (slug.ends_with('-')) slug.pop_back();
	return "cc-issue-" + std::to_string(issue_number) + (slug.empty() ? "" : "-" + slug);
}

Verdict authorize(const std::vector<projects::ProjectCodeRow>& projects, const std::string& repo_origin, const std::string& actor, const std::string& issue_author,
	const std::vector<std::string>& trusted_actors) {
	const auto wanted = repo_key(repo_origin);
	const auto project = std::find_if(projects.begin(), projects.end(), [&](const auto& row) { return !wanted.empty() && repo_key(row.repo_origin.value_or("")) == wanted; });
	if (project == projects.end()) return {Verdict::Kind::reject, "project_unregistered", repo_origin + " は Cc の project registry に無い", std::nullopt};
	if (!project->github_issue_workflow) return {Verdict::Kind::reject, "project_opted_out", project->code + " は GitHub Issue ワークフローが OFF", std::nullopt};
	const auto trusted = [&](const std::string& login) {
		const auto key = ascii_lower(js_trim(login));
		return !key.empty() && std::any_of(trusted_actors.begin(), trusted_actors.end(), [&](const auto& known) { return ascii_lower(js_trim(known)) == key; });
	};
	if (trusted(issue_author) || trusted(actor)) return {Verdict::Kind::allow, "", "", *project};
	return {Verdict::Kind::needs_approval, "", "起票 @" + issue_author + " / ラベル @" + actor + " はどちらも信頼実行者ではない", *project};
}

std::string body_sha256(const std::string& body) { return lapilli::crypto::sha256_hex(lapilli::text::js_trim_end(body)); }

bool is_same_trigger(const Run& run, const Trigger& trigger) {
	const auto same = [](const std::string& a, const std::string& b) { return ascii_lower(a) == ascii_lower(b); };
	return run.issue_body_sha256 && same(run.repo_origin, trigger.repo_origin) && run.issue_number == trigger.issue_number && same(run.label, trigger.label) &&
		same(run.actor, trigger.actor) && same(run.issue_author, trigger.issue_author) && run.issue_url == trigger.issue_url && body_sha256(trigger.issue_body) == *run.issue_body_sha256;
}

Transition decide(const TransitionInput& input) {
	const auto& run = input.run;
	const bool stale = input.now - run.updated_at >= kRecoveryGraceMs;
	if (run.status == "queued") {
		//本文を確かめられる行は、始める側が次の回に進める
		if (input.stored_body_verified || !stale) return {};
		if (!run.issue_body_sha256) return mark("dispatch_unknown", "旧バージョンの委託起動結果が不明です。重複起動を避けて照合を継続します", "failed");
		return mark("failed", "Issue 本文の永続化を確認できないまま復旧期限を超えました。自動起動しません", "failed");
	}
	//TS 版は委託の記録と照らし続ける (dispatch_unknown)。C++ 版は ID を控える前に止まると照らせないので、人がやり直しを決める
	if (run.status == "dispatching") {
		return stale ? mark("failed", "作業を台帳に積めたか確かめられません。重複を避けて自動では積み直しません", "failed") : Transition{};
	}
	const auto& local_pr = input.local_pr;
	if (run.status == "running") {
		if (local_pr) {
			auto out = mark("pr_submitted", std::nullopt);
			out.local_pr_id = local_pr->id;
			return out;
		}
		if (input.task_status == "failed") return mark("failed", input.task_error, "failed");
		if (input.task_status == "completed") return mark("skipped", "委託は完了しましたが PR は提出されませんでした (コード修正なしの判断)", "skipped");
		return {};
	}
	if (run.status != "pr_submitted" && run.status != "review_passed") return {};
	if (!local_pr) return {};
	if (local_pr->status == "merged") return mark("failed", "GitHub PR を作る前に local PR がマージされました。GitHub への反映は手動で確認してください", "failed");
	if (local_pr->status != "open") return mark("failed", "local PR が " + local_pr->status + " になりました", "failed");
	if (local_pr->check_status == "failed" || local_pr->check_status == "action_required") return mark("failed", "審査が " + local_pr->check_status + " で止まりました", "failed");
	return is_review_passed(*local_pr) ? Transition{Transition::Kind::publish, "", std::nullopt, std::nullopt, ""} : Transition{};
}

bool is_review_passed(const pr::LocalPrSummary& local_pr) { return local_pr.status == "open" && local_pr.check_status == "test_ok"; }

bool is_review_target(const Run& run, const pr::LocalPrSummary& local_pr) {
	return (!run.local_pr_id || *run.local_pr_id == local_pr.id) && repo_key(local_pr.repository) == repo_key(run.repo_origin) && local_pr.head_ref == run.branch;
}

std::optional<pr::LocalPrSummary> find_local_pr(const Run& run, const std::vector<pr::LocalPrSummary>& local_prs) {
	const bool bound = run.local_pr_id && !run.local_pr_id->empty();
	const auto it = std::find_if(local_prs.begin(), local_prs.end(), [&](const auto& row) { return bound ? row.id == *run.local_pr_id : is_review_target(run, row); });
	return it == local_prs.end() ? std::nullopt : std::optional(*it);
}

} // namespace concordia::github_issues
