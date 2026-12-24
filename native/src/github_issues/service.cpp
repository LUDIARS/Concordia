// Domain: github-issue-workflow
#include "github_issues/service.hpp"

#include "github_issues/texts.hpp"
#include "pr/normalize.hpp"
#include "shared/repo_origin.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace concordia::github_issues {

namespace {

constexpr std::string_view kTaskPrefix = "federation:";
constexpr const char* kOptedOut = "プロジェクトが GitHub Issue ワークフローから外れたため起動しません";
constexpr const char* kNotTarget = "保存済み run のプロジェクトは GitHub Issue ワークフロー対象外です";
constexpr const char* kLostTask = "作業の状態を台帳で確かめられません (Cc の再起動などで台帳から消えました)。Revisor の local PR が出るのを待っています";

std::string task_id_of(const Run& run) {
	const auto id = run.delegation_run_id.value_or("");
	return id.starts_with(kTaskPrefix) ? id.substr(kTaskPrefix.size()) : std::string();
}

RunPatch to_status(const char* status, std::optional<std::string> detail = std::nullopt) {
	RunPatch patch;
	patch.status = status;
	patch.detail = std::move(detail);
	return patch;
}

} // namespace

void Service::log(const std::string& event, const Run& run, const std::string& more) const {
	if (ports_.log) ports_.log("github issues: " + event + " repo=" + run.repo_origin + " issue=" + std::to_string(run.issue_number) + " run=" + run.id + (more.empty() ? "" : " " + more));
}

void Service::comment(const Run& run, const std::string& body) const {
	try {
		gateway_.comment(run.repo_origin, run.issue_number, body);
	} catch (const std::exception&) {
		log("comment failed", run);
	}
}

//repo_origin は登録と照らし、owner/name の形を確かめた物
std::string Service::body_path(const Run& run) const {
	auto name = run.repo_origin;
	if (const auto slash = name.find('/'); slash != std::string::npos) name.replace(slash, 1, "__");
	return (std::filesystem::path(ports_.body_dir) / (name + "-" + std::to_string(run.issue_number) + ".md")).string();
}

std::optional<std::string> Service::verified_body(const Run& run) const {
	if (!run.issue_body_sha256 || !pr::is_owner_repo(run.repo_origin)) return std::nullopt;
	std::ifstream in(body_path(run), std::ios::binary);
	if (!in) return std::nullopt;
	std::stringstream content;
	content << in.rdbuf();
	auto body = body_of_file(content.str());
	return body_sha256(body) == *run.issue_body_sha256 ? std::optional(std::move(body)) : std::nullopt;
}

Outcome Service::fail(const Run& run, const std::string& expected, const std::string& detail) {
	auto failed = store_.update(run.id, expected, to_status("failed", detail)).value_or(run);
	log("failed", failed);
	return {"failed", std::move(failed)};
}

bool Service::is_opted_in(const Run& run) const {
	const auto rows = ports_.projects();
	return std::any_of(rows.begin(), rows.end(), [&](const auto& row) { return row.code == run.project_code && row.github_issue_workflow; });
}

//人が押した承認だけを印にする。誰が承認したか残っていない run には付けない
std::optional<federation::TaskApproval> Service::approval_of(const Run& run, const std::optional<std::string>& approved_by) const {
	if (!approved_by) return std::nullopt;
	federation::TaskApproval out;
	const auto card = ports_.card_id ? ports_.card_id(run.id) : std::nullopt;
	out.card_id = card.value_or("github-issue-run:" + run.id);
	out.answer = "この Issue の作業を承認する";
	out.approved_by = *approved_by;
	out.approved_at = run.updated_at;
	return out;
}

Outcome Service::start(const Run& run, const std::optional<std::string>& approved_by) {
	if (run.status != "ready") return {"duplicate", std::nullopt};
	const auto body = verified_body(run);
	if (!body) return fail(run, "ready", "保存済み Issue 本文の完全性を確認できないため、委託を起動しません");
	//積む前に確保する。二重に押されても 2 つ積まない
	const auto claimed = store_.update(run.id, "ready", to_status("dispatching", std::optional<std::string>()));
	if (!claimed) return {"duplicate", std::nullopt};
	auto nonce = store_.new_uuid();
	std::erase(nonce, '-');
	std::string task_id;
	try {
		task_id = ports_.submit(run.project_code.value_or(""), fix_brief(run, *body, nonce), approval_of(run, approved_by));
	} catch (const std::exception& error) {
		//投げたときは積まれていない
		auto failed = fail(run, "dispatching", public_text(error.what()));
		comment(run, failed_comment("修正の委託を起動できませんでした。詳細は Concordia の内部 run を確認してください"));
		return failed;
	}
	RunPatch patch = to_status("running");
	patch.detail = std::optional<std::string>();
	patch.delegation_run_id = std::string(kTaskPrefix) + task_id;
	auto updated = store_.update(run.id, "dispatching", patch).value_or(run);
	log("queued a task", updated, "task=" + task_id);
	//受け付けたと言うのは、積めてから
	comment(updated, accepted_comment(updated));
	return {"dispatched", std::move(updated)};
}

Outcome Service::dispatch(const Trigger& trigger) {
	const auto settings = ports_.settings();
	auto verdict = authorize(ports_.projects(), trigger.repo_origin, trigger.actor, trigger.issue_author, settings.trusted_actors);
	if (verdict.kind == Verdict::Kind::reject || !pr::is_owner_repo(trigger.repo_origin)) {
		//対象外は静かに落とす。外の人へ Cc の設定を返さない
		if (ports_.log) ports_.log("github issues: rejected issue=" + std::to_string(trigger.issue_number) + " reason=" + (verdict.reason.empty() ? "invalid_repository" : verdict.reason));
		return {"rejected", std::nullopt};
	}
	store_.touch_actor(trigger.issue_author, "author", trigger.repo_origin, trigger.issue_number);
	store_.touch_actor(trigger.actor, "labeler", trigger.repo_origin, trigger.issue_number);

	auto run = store_.create(trigger, *verdict.project);
	if (!run) {
		run = store_.find_by_issue(trigger.repo_origin, trigger.issue_number, trigger.label);
		if (!run || run->status != "queued" || !run->issue_body_sha256) return {"duplicate", std::nullopt};
		//続きは、受けたときの人で決める。後の配送の人に差し替えない
		verdict = authorize(ports_.projects(), run->repo_origin, run->actor, run->issue_author, settings.trusted_actors);
		if (verdict.kind == Verdict::Kind::reject) return fail(*run, "queued", kNotTarget);
	}
	if (!verified_body(*run)) {
		if (!is_same_trigger(*run, trigger)) return fail(*run, "queued", "保存済み Issue 本文を検証できず、同一本文の配送も確認できません。自動起動しません");
		std::filesystem::create_directories(ports_.body_dir);
		std::ofstream out(body_path(*run), std::ios::binary | std::ios::trunc);
		out << stored_body_file(*run, trigger.issue_body);
		if (!out.flush()) return fail(*run, "queued", "Issue 本文を保存できませんでした");
	}
	const bool waits = verdict.kind == Verdict::Kind::needs_approval;
	const auto prepared = store_.update(run->id, "queued", to_status(waits ? "awaiting_approval" : "ready", waits ? std::optional(verdict.detail) : std::nullopt));
	if (!prepared) return {"duplicate", std::nullopt};
	if (!waits) return start(*prepared);
	log("waits for approval", *prepared);
	comment(*prepared, awaiting_approval_comment(*prepared));
	return {"awaiting_approval", prepared};
}

void Service::resume_queued() {
	const auto trusted = ports_.settings().trusted_actors;
	for (const auto& run : store_.list({"queued"}, 200)) {
		if (!verified_body(run)) continue;
		const auto verdict = authorize(ports_.projects(), run.repo_origin, run.actor, run.issue_author, trusted);
		if (verdict.kind == Verdict::Kind::reject) {
			fail(run, "queued", kNotTarget);
			continue;
		}
		const bool waits = verdict.kind == Verdict::Kind::needs_approval;
		const auto prepared = store_.update(run.id, "queued", to_status(waits ? "awaiting_approval" : "ready", waits ? std::optional(verdict.detail) : std::nullopt));
		if (prepared && waits) comment(*prepared, awaiting_approval_comment(*prepared));
	}
	for (const auto& run : store_.list({"ready"}, 200)) {
		if (!is_opted_in(run)) {
			fail(run, "ready", kOptedOut);
			continue;
		}
		//積む前に Cc が落ちた run。今の設定で人の承認が要るなら、承認が済んでいたかは分からないので聞き直す
		const auto verdict = authorize(ports_.projects(), run.repo_origin, run.actor, run.issue_author, trusted);
		if (verdict.kind != Verdict::Kind::needs_approval) {
			start(run);
			continue;
		}
		if (const auto asked = store_.update(run.id, "ready", to_status("awaiting_approval", verdict.detail))) comment(*asked, awaiting_approval_comment(*asked));
	}
}

void Service::apply(const Run& run, const Transition& next, const std::string& summary) {
	const auto reason = next.detail ? std::optional(public_text(*next.detail)) : std::nullopt;
	//ランナーの要約は、外の人の文に動かされたかもしれない。画面にだけ残し、Issue へは書かない
	RunPatch patch = to_status(next.status.c_str());
	patch.detail = reason && !summary.empty() ? std::optional(*reason + "\n" + public_text(summary)) : reason;
	patch.local_pr_id = next.local_pr_id;
	const auto updated = store_.update(run.id, run.status, patch);
	if (!updated) return;
	log("moved to " + next.status, *updated);
	if (!next.notify.empty()) comment(*updated, next.notify == "skipped" ? skipped_comment(reason.value_or("")) : failed_comment(reason.value_or("")));
}

void Service::advance(const Run& run, const std::vector<pr::LocalPrSummary>& local_prs) {
	const auto local_pr = find_local_pr(run, local_prs);
	TransitionInput input{run, "", "", local_pr, false, store_.now()};
	std::string summary;
	if (run.status == "running" && !local_pr) {
		const auto id = task_id_of(run);
		const auto task = id.empty() ? std::nullopt : ports_.task(id);
		if (!task) {
			//台帳から消えても、ランナーは作業を続けて PR を出すかもしれない。しばらく待ってから人へ返す
			if (run.detail != kLostTask) {
				RunPatch patch;
				patch.detail = std::optional<std::string>(kLostTask);
				store_.update(run.id, "running", patch);
				return;
			}
			if (input.now - run.updated_at < kLostTaskGraceMs) return;
			input.task_status = "failed";
			input.task_error = "作業の結果を確かめられませんでした (Cc の再起動などで台帳から消えました)";
		} else {
			summary = task->summary;
			using Kind = TaskState::Kind;
			if (task->kind == Kind::done) input.task_status = "completed";
			else if (task->kind != Kind::running) input.task_status = "failed";
			input.task_error = task->kind == Kind::rejected ? "精査で断られました" : task->kind == Kind::needs_human ? "作業に人の判断が要ります" : "作業を引き受けたランナーが失敗を返しました";
		}
	}
	const auto next = decide(input);
	if (next.kind == Transition::Kind::mark) return apply(run, next, summary);
	if (next.kind == Transition::Kind::wait) return;
	RunPatch passed = to_status("review_passed");
	passed.detail.reset();
	passed.local_pr_id = local_pr->id;
	if (const auto updated = store_.update(run.id, run.status, passed)) publish(*updated, local_pr);
}

void Service::publish(const Run& run, const std::optional<pr::LocalPrSummary>& local_pr) {
	try {
		//状態の移り変わりだけに頼らず、出す入口でも審査と対象を確かめる
		if (!local_pr || !is_review_passed(*local_pr)) throw std::runtime_error("Revisor の審査通過を確認できないため GitHub PR を公開できません");
		if (!is_review_target(run, *local_pr)) throw std::runtime_error("Revisor の審査対象が Issue のリポジトリ・ブランチと一致しません");
		ports_.push(run.repo_path, run.branch, "concordia-github-issue:" + run.id);
		//やり直しや手作業で、もう PR があることがある
		const auto existing = gateway_.pull_request_by_head(run.repo_origin, run.branch);
		const auto summary = lapilli::text::js_trim(local_pr->body.value_or(""));
		const auto url = existing ? *existing
			: gateway_.create_pull_request({run.repo_origin, run.branch, ports_.settings().base_branch, pull_request_title(run),
				  pull_request_body(run, summary, "- Revisor local PR `" + local_pr->id + "` の審査を通過 (checkStatus=" + local_pr->check_status + ")")});
		RunPatch patch = to_status("published", existing ? std::optional<std::string>("既存 PR を再利用") : std::nullopt);
		patch.github_pr_url = url;
		store_.update(run.id, "", patch);
		log("published", run, "pr=" + url);
		comment(run, published_comment(url, summary));
	} catch (const std::exception& error) {
		fail(run, "", public_text(error.what()));
	}
}

void Service::track() {
	resume_queued();
	//積んだ所までの後始末は手元の表だけで済む。Revisor の不調で遅らせない
	for (const auto& run : store_.list({"queued", "dispatching"}, 200)) {
		const auto next = decide({run, "", "", std::nullopt, run.status == "queued" && verified_body(run).has_value(), store_.now()});
		if (next.kind == Transition::Kind::mark) apply(run, next);
	}
	const auto active = store_.list({"running", "pr_submitted", "review_passed"}, 200);
	if (active.empty()) return;
	const auto local_prs = ports_.local_prs();
	for (const auto& run : active) advance(run, local_prs);
}

PollResult Service::poll() {
	PollResult out;
	const auto label = ports_.settings().label;
	for (const auto& project : ports_.projects()) {
		if (!project.github_issue_workflow) continue;
		const auto repo = shared::normalize_repo_origin(project.repo_origin.value_or(""));
		const auto warn = [&](const std::string& message) {
			if (ports_.log) ports_.log("github issues: poll " + message + " project=" + project.code);
		};
		if (!pr::is_owner_repo(repo)) {
			warn("skipped (repo_origin is not a GitHub URL)");
			continue;
		}
		std::vector<GhIssue> issues;
		try {
			issues = gateway_.labeled_issues(repo, label);
		} catch (const std::exception&) {
			warn("failed");
			continue;
		}
		for (const auto& issue : issues) {
			++out.scanned;
			const auto matched = std::find_if(issue.labels.begin(), issue.labels.end(), [&](const auto& name) { return same_label(name, label); });
			if (matched == issue.labels.end()) continue;
			const auto existing = store_.find_by_issue(repo, issue.number, *matched);
			if (existing && existing->status != "queued") continue;
			//起票した人をラベルを付けた人の代わりにすると、信頼する人の Issue に第三者がラベルを付けるだけで通ってしまう
			std::optional<std::string> actor;
			try {
				actor = gateway_.label_actor(repo, issue.number, *matched);
			} catch (const std::exception&) {
			}
			if (!actor) {
				warn("skipped an issue (the label actor is unknown) issue=" + std::to_string(issue.number));
				continue;
			}
			const auto outcome = dispatch({repo, issue.number, issue.title, issue.body, issue.url, *matched, *actor, issue.author});
			if (outcome.kind == "dispatched" || outcome.kind == "awaiting_approval") ++out.dispatched;
		}
	}
	return out;
}

} // namespace concordia::github_issues
