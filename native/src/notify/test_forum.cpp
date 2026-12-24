// Domain: chat-platforms
// 審査の掲示の同期の中身 (P7i)。説明は test_forum.hpp。
#include "notify/test_forum.hpp"

#include "desk/policy.hpp"
#include "shared/narrow.hpp"
#include "shared/redact.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <map>
#include <set>

namespace concordia::notify {

namespace {

using lapilli::Json;

std::string num(double value) { return lapilli::json::number_to_js_string(value); }

//TS 版 clip (UTF-16 で切り、サロゲートの組の途中なら組ごと落とす)
std::string clip(std::string_view text, std::size_t max) { return desk::js_slice(text, max); }

//value.split(/\r?\n/)
std::vector<std::string> split_lines(const std::string& text) {
	std::vector<std::string> out;
	std::size_t start = 0;
	while (true) {
		const auto newline = text.find('\n', start);
		if (newline == std::string::npos) {
			out.push_back(text.substr(start));
			break;
		}
		std::size_t end = newline;
		if (end > start && text[end - 1] == '\r') --end;
		out.push_back(text.substr(start, end - start));
		start = newline + 1;
	}
	return out;
}

std::string join(const std::vector<std::string>& lines, std::string_view separator) {
	std::string out;
	for (std::size_t i = 0; i < lines.size(); ++i) {
		if (i > 0) out.append(separator);
		out += lines[i];
	}
	return out;
}

std::string blockquote(const std::string& value, std::size_t max) {
	auto lines = split_lines(clip(shared::redact_secrets(value), max));
	for (auto& line : lines) line = "> " + line;
	return join(lines, "\n");
}

std::vector<std::string> failure_detail_lines(const pr::LocalPrDetail& detail) {
	std::vector<std::string> lines;
	if (detail.review_error) {
		lines.emplace_back("**審査エラー**");
		lines.push_back(blockquote(*detail.review_error, 500));
	}
	if (!detail.blockers.empty()) {
		lines.emplace_back("**審査失敗の理由**");
		for (std::size_t i = 0; i < detail.blockers.size() && i < 8; ++i) lines.push_back("- " + clip(shared::redact_secrets(detail.blockers[i]), 220));
		if (detail.blockers.size() > 8) lines.push_back("- 他 " + std::to_string(detail.blockers.size() - 8) + " 件");
	}
	if (!detail.failed_tests.empty()) {
		lines.emplace_back("**失敗したテスト**");
		for (std::size_t i = 0; i < detail.failed_tests.size() && i < 3; ++i) {
			const auto& test = detail.failed_tests[i];
			const std::string exit_code = test.exit_code ? " (exit " + num(*test.exit_code) + ")" : "";
			const std::string reason = test.reason ? " — " + clip(shared::redact_secrets(*test.reason), 160) : "";
			lines.push_back("- " + clip(shared::redact_secrets(test.name), 100) + exit_code + reason);
			if (test.output && !test.output->text.empty()) {
				const std::string tail = test.output->truncated ? "[末尾のみ・秘匿値はマスク済み]\n" : "[秘匿値はマスク済み]\n";
				lines.push_back(blockquote(tail + test.output->text, 650));
			}
		}
		if (detail.failed_tests.size() > 3) lines.push_back("- 他 " + std::to_string(detail.failed_tests.size() - 3) + " 件");
	}
	return lines;
}

std::vector<std::string> detail_lines(const pr::LocalPrDetail& detail, bool include_failure_details) {
	std::vector<std::string> lines;
	if (detail.decision_label) lines.push_back("**判定** " + *detail.decision_label);
	if (detail.risk_score) {
		const std::string threshold = detail.risk_threshold ? " / 閾値 " + num(*detail.risk_threshold) : "";
		const std::string band = detail.risk_band_label ? " (" + *detail.risk_band_label + ")" : "";
		lines.push_back("**マージリスク** " + num(*detail.risk_score) + band + threshold);
	}
	if (detail.tests_ran) lines.push_back("**テスト** " + num(detail.tests_passed.value_or(0)) + "/" + num(*detail.tests_ran) + " passed");
	if (detail.security_status) lines.push_back("**セキュリティスキャン** " + *detail.security_status);
	lines.push_back(std::string("**動作確認** ") + (detail.runtime_verification_required ? "人間による動作確認が必要" : "登録テストで足りる"));
	if (detail.auto_merge) {
		lines.push_back(std::string("**オートマージ** ") + (detail.auto_merge->merged ? "済み" : "見送り") + " — " + detail.auto_merge->reason);
	}
	lines.push_back(std::string("**マージ可否** ") + (detail.mergeable ? "マージOK" : "保留"));
	if (include_failure_details || detail.decision_state == std::optional<std::string>("failed")) {
		for (auto& line : failure_detail_lines(detail)) lines.push_back(std::move(line));
	} else if (!detail.blockers.empty()) {
		lines.emplace_back("**判断事項**");
		for (std::size_t i = 0; i < detail.blockers.size() && i < 8; ++i) lines.push_back("- " + clip(detail.blockers[i], 180));
		if (detail.blockers.size() > 8) lines.push_back("- 他 " + std::to_string(detail.blockers.size() - 8) + " 件");
	}
	if (detail.body) lines.emplace_back("**PR 説明** 全文はこのスレッドの「PR 本文」レポートに掲載します。");
	return lines;
}

//TS 版 prKey (repo は小文字に。C++ 版は ASCII だけを畳む)
std::string pr_key(const std::string& origin, double number) { return lapilli::text::ascii_lower(origin) + "#" + num(number); }

//TS 版 normalizedPath
std::string normalized_path(const std::string& value) {
	std::string out = value;
	std::replace(out.begin(), out.end(), '\\', '/');
	while (!out.empty() && out.back() == '/') out.pop_back();
	return lapilli::text::ascii_lower(out);
}

bool has_changed_spawn_target(const TestSurfaceRow& surface, const TestForumCandidate& candidate) {
	return !surface.repo_root_path || surface.repo_root_path->empty() || !surface.head_branch || surface.head_branch->empty() ||
		normalized_path(*surface.repo_root_path) != normalized_path(candidate.repo_root_path) || *surface.head_branch != candidate.head_branch;
}

bool is_announced_status(const std::string& status) {
	return status == "queued" || status == "running" || status == "test_ok" || status == "failed" || status == "action_required";
}

bool is_announced_transition(const std::optional<std::string>& previous, const std::string& next) {
	if (previous == next) return false;
	return is_announced_status(next);
}

bool has_test_controls(const TestForumCandidate& candidate) {
	return candidate.check_status == "test_ok" && candidate.detail && candidate.detail->mergeable;
}

std::int64_t row_number(double number) { return static_cast<std::int64_t>(number); }

} // namespace

Json candidate_json(const TestForumCandidate& candidate) {
	Json out = Json::object();
	out["repoOrigin"] = candidate.repo_origin;
	out["prNumber"] = candidate.pr_number;
	out["pullRequestId"] = candidate.pull_request_id;
	out["title"] = candidate.title;
	out["url"] = candidate.url ? Json(*candidate.url) : Json(nullptr);
	out["headBranch"] = candidate.head_branch;
	out["headSha"] = candidate.head_sha;
	out["repoRootPath"] = candidate.repo_root_path;
	out["worktreePath"] = candidate.worktree_path ? Json(*candidate.worktree_path) : Json(nullptr);
	out["checkStatus"] = candidate.check_status;
	out["sessionId"] = candidate.session_id ? Json(*candidate.session_id) : Json(nullptr);
	out["mentionUserIds"] = Json::array();
	out["detail"] = candidate.detail ? pr::local_pr_detail_json(*candidate.detail) : Json(nullptr);
	out["contentHash"] = candidate.content_hash;
	return out;
}

TestForumTerminal terminal_of(const pr::TerminalLocalPr& pr) {
	return TestForumTerminal{pr.pull_request_id, pr.review_report_version, pr.repository, pr.number, pr.status, pr.merge_commit_sha};
}

std::vector<TestForumCandidate> build_test_forum_candidates(const std::vector<pr::OpenLocalPr>& prs) {
	std::vector<TestForumCandidate> out;
	for (const auto& pr : prs) {
		TestForumCandidate candidate;
		candidate.repo_origin = pr.repository;
		candidate.pr_number = pr.number;
		candidate.pull_request_id = pr.id;
		candidate.title = pr.title;
		candidate.head_branch = pr.head_ref;
		candidate.head_sha = pr.head_sha;
		candidate.repo_root_path = pr.repository_root_path;
		candidate.check_status = pr.check_status;
		candidate.session_id = pr.session_id;
		candidate.detail = pr.detail;
		//描画の元の指紋 (メンションは入れない)
		Json fingerprint = Json::object();
		fingerprint["title"] = pr.title;
		fingerprint["headSha"] = pr.head_sha;
		fingerprint["checkStatus"] = pr.check_status;
		fingerprint["detail"] = pr::local_pr_detail_json(pr.detail);
		candidate.content_hash = lapilli::crypto::sha256_hex(lapilli::json::stringify(fingerprint));
		out.push_back(std::move(candidate));
	}
	return out;
}

std::string check_status_label(const std::string& check_status, const std::optional<std::string>& decision_state) {
	if (check_status == "action_required" && decision_state == std::optional<std::string>("failed")) return "審査失敗";
	static const std::map<std::string, std::string> labels = {{"queued", "審査待ち"}, {"running", "審査中"}, {"test_ok", "Test OK"},
		{"failed", "審査失敗"}, {"action_required", "人間の判断が必要"}, {"merged", "マージ済み"}, {"closed", "クローズ済み"}};
	const auto found = labels.find(check_status);
	return found == labels.end() ? check_status : found->second;
}

std::vector<std::string> desired_test_forum_status_tags(const std::string& check_status, bool mergeable) {
	if (check_status == "failed") return {"審査失敗"};
	if (check_status == "action_required") return {"人間判断"};
	if (check_status == "test_ok") return mergeable ? std::vector<std::string>{"テストOK", "マージOK"} : std::vector<std::string>{"テストOK"};
	return {"審査中"};
}

std::vector<std::string> reconcile_test_forum_tag_ids(const std::vector<ForumTag>& available, const std::vector<std::string>& applied,
	const std::string& check_status, bool mergeable) {
	const auto& managed_names = test_forum_status_tag_names();
	std::map<std::string, std::string> by_name;	//同じ名前は後ろが勝つ (new Map と同じ)
	std::set<std::string> managed_ids;
	for (const auto& tag : available) {
		by_name[tag.name] = tag.id;
		if (std::find(managed_names.begin(), managed_names.end(), tag.name) != managed_names.end()) managed_ids.insert(tag.id);
	}
	std::vector<std::string> desired;
	for (const auto& name : desired_test_forum_status_tags(check_status, mergeable)) {
		const auto found = by_name.find(name);
		if (found == by_name.end() || found->second.empty()) throw std::runtime_error("Test Forum status tag is unavailable: " + name);
		desired.push_back(found->second);
	}
	std::vector<std::string> out;
	const auto add = [&out](const std::string& id) {
		if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
	};
	for (const auto& id : applied) {
		if (!managed_ids.contains(id)) add(id);
	}
	for (const auto& id : desired) add(id);
	return out;
}

std::string test_forum_thread_name(const TestForumCandidate& candidate) {
	const auto slash = candidate.repo_origin.rfind('/');
	const std::string repo = slash == std::string::npos ? candidate.repo_origin : candidate.repo_origin.substr(slash + 1);
	return clip(desk::js_collapse_spaces("[" + repo + " #" + num(candidate.pr_number) + "] " + candidate.title), 100);
}

std::string test_forum_starter_content(const TestForumCandidate& candidate) {
	const std::string number = "#" + num(candidate.pr_number);
	std::vector<std::string> lines;
	lines.push_back("**Revisor 審査レポート** " + (candidate.url ? "[" + number + "](" + *candidate.url + ")" : number));
	lines.push_back("**Repo** `" + candidate.repo_origin + "`");
	lines.push_back("**状態** " + check_status_label(candidate.check_status, candidate.detail ? candidate.detail->decision_state : std::nullopt));
	lines.push_back("**Head** `" + candidate.head_branch + "`");
	if (candidate.detail) {
		for (auto& line : detail_lines(*candidate.detail, candidate.check_status == "failed")) lines.push_back(std::move(line));
	}
	lines.emplace_back(
		"PR 本文、審査開始、各チェックの実行・結果、レビュー内容、スキップ理由と最終結果をこのスレッドへ記録します。長い内容は添付テキストで読めます。"
		"通常のコメントではテストセッションを起動しません。必要な場合だけ操作面の「テスト開始」を使ってください。");
	return clip(join(lines, "\n"), 2000);
}

std::string test_forum_status_change_message(const TestForumCandidate& candidate) {
	if (candidate.check_status == "running") return "🔎 審査を開始しました。各チェックとレビューの実行内容・結果をこのスレッドへ記録します。";
	if (candidate.check_status == "queued") return "⏳ 審査待ちです。PR 本文と、開始後の詳細レポートをこのスレッドで確認できます。";
	if (candidate.check_status == "test_ok") {
		const bool mergeable = candidate.detail && candidate.detail->mergeable;
		return join({"✅ 審査を通過しました (Test OK)。", "チェック・レビュー・スキップ理由の詳細は、このスレッドのレポートをご確認ください。",
						!mergeable ? "⏸️ マージ保留: Revisor のブロック理由を解消してください。" : "🔀 マージOK: 確認後、操作面の「マージ」で squash merge できます。"},
			"\n");
	}
	if (candidate.check_status == "failed" || (candidate.detail && candidate.detail->decision_state == std::optional<std::string>("failed"))) {
		std::vector<std::string> lines = {"❌ 審査に失敗しました。対応セッションは以下の投稿内容を先に確認してください。"};
		if (candidate.detail) {
			for (auto& line : failure_detail_lines(*candidate.detail)) lines.push_back(std::move(line));
		}
		return clip(join(lines, "\n"), 2000);
	}
	std::vector<std::string> quoted;
	if (candidate.detail) {
		for (std::size_t i = 0; i < candidate.detail->blockers.size() && i < 3; ++i) quoted.push_back("> " + clip(candidate.detail->blockers[i], 200));
	}
	return "⚠️ 審査は完了しましたが人間の判断が必要です。\n" + join(quoted, "\n");
}

std::string test_forum_merged_message(double pr_number) {
	return "✅ #" + num(pr_number) + " をマージしました。テスト・QA セッションを終了して、このスレッドを閉じます。";
}

Json reconcile_result_json(const TestForumReconcileResult& result) {
	Json out = Json::object();
	out["scanned"] = result.scanned;
	out["kept"] = result.kept;
	out["updated"] = result.updated;
	out["created"] = result.created;
	out["closed"] = result.closed;
	out["failed"] = result.failed;
	return out;
}

TestForumReconcileResult reconcile_test_forum(TestForumReconcileInput input) {
	TestForumReconcileResult result;
	auto& surfaces = *input.surfaces;
	auto& adapter = input.adapter;
	const auto warn = [&input](const std::string& message) {
		if (input.warn) input.warn(message);
	};
	std::vector<TestForumCandidate> candidates = std::move(input.candidates);
	const auto& terminals = input.terminals;
	//記録済みの PR は頭で 1 回だけ読む (終局の PR ごとに引かない)
	std::optional<std::set<std::string>> recorded;
	if (!terminals.empty() && input.terminal_detail) {
		recorded.emplace();
		for (const auto& row : surfaces.list_recorded_pr_keys()) recorded->insert(pr_key(row.repo_origin, static_cast<double>(row.pr_number)));
	}
	std::set<std::string> candidate_keys;
	for (const auto& candidate : candidates) candidate_keys.insert(pr_key(candidate.repo_origin, candidate.pr_number));
	//短い審査は一覧の間にマージまで済むことがある。審査の記録を持つ (版 1) 未掲載の終局 PR だけを候補に足す
	for (const auto& terminal : terminals) {
		const auto key = pr_key(terminal.repo_origin, terminal.pr_number);
		if (terminal.review_report_version != 1 || !terminal.pull_request_id || !input.terminal_detail || !recorded || recorded->contains(key) ||
			candidate_keys.contains(key)) {
			continue;
		}
		try {
			auto detail = input.terminal_detail(*terminal.pull_request_id);
			if (!detail.review_report) throw std::runtime_error("Terminal review history is unavailable");
			TestForumCandidate candidate;
			candidate.repo_origin = terminal.repo_origin;
			candidate.pr_number = terminal.pr_number;
			candidate.pull_request_id = *terminal.pull_request_id;
			candidate.title = detail.title.value_or("#" + num(terminal.pr_number));
			candidate.head_branch = detail.head_ref.value_or("unknown");
			candidate.head_sha = detail.head_sha.value_or(detail.review_report->head_sha);
			candidate.check_status = terminal.status;
			candidate.content_hash = lapilli::crypto::sha256_hex(lapilli::json::stringify(pr::local_pr_detail_json(detail)));
			candidate.detail = std::move(detail);
			candidates.push_back(std::move(candidate));
			candidate_keys.insert(key);
		} catch (const std::exception& error) {
			result.failed += 1;
			warn("test-forum terminal report unavailable #" + num(terminal.pr_number) + ": " + error.what());
		}
	}
	std::map<std::string, const TestForumCandidate*> candidates_by_pr;
	for (const auto& candidate : candidates) candidates_by_pr[pr_key(candidate.repo_origin, candidate.pr_number)] = &candidate;
	std::map<std::string, const TestForumTerminal*> terminal_by_pr;
	for (const auto& terminal : terminals) terminal_by_pr[pr_key(terminal.repo_origin, terminal.pr_number)] = &terminal;
	const auto existing = surfaces.list_open();
	result.scanned = shared::narrow<int>(existing.size());
	std::set<std::string> kept_keys;
	//1 投稿の Discord の失敗で同期全体を止めない (DB を書き戻さないので次の周期にやり直す)
	const auto isolate = [&result, &warn](const std::string& label, const std::function<void()>& run) {
		try {
			run();
		} catch (const std::exception& error) {
			result.failed += 1;
			warn("test-forum surface " + label + " failed: " + error.what());
		}
	};
	//新しい操作面を描く。周期の始めに読んだ行ではなく描く直前の行で描き、描いている間に状態が進んだら今の状態で描き直す
	const auto render_controls = [&surfaces, &adapter](std::int64_t surface_id) {
		if (!adapter.render) return;
		const auto current = surfaces.find_open(surface_id);
		if (!current || current->controls_message_id) return;
		const auto rendered_run_state = current->run_state;
		const auto message_id = adapter.render(*current);
		surfaces.set_controls_message_id(surface_id, message_id);
		const auto latest = surfaces.find_open(surface_id);
		if (latest && latest->run_state != rendered_run_state && adapter.refresh_controls) adapter.refresh_controls(*latest);
	};
	for (const auto& surface : existing) {
		const auto key = pr_key(surface.repo_origin, static_cast<double>(surface.pr_number));
		const auto found = candidates_by_pr.find(key);
		if (found == candidates_by_pr.end()) {
			if (input.in_scope && !input.in_scope(surface.repo_origin)) {
				isolate(key, [&] {
					adapter.close(surface, "candidate-unavailable");
					surfaces.close(surface.id, "candidate-unavailable");
					result.closed += 1;
				});
				continue;
			}
			//終局の一覧が読めないのは決着の証拠にならない。決着を書けるまで投稿を残す
			if (input.terminal_detail && !terminal_by_pr.contains(key)) continue;
			isolate(key, [&] {
				const auto terminal = terminal_by_pr.find(key);
				const bool merged = terminal != terminal_by_pr.end() && terminal->second->status == "merged";
				const std::string reason = merged ? "merged" : "candidate-unavailable";
				if (terminal != terminal_by_pr.end() && terminal->second->pull_request_id && input.terminal_detail && adapter.post_review_report) {
					//閉じる投稿の分だけ読む。読めない・届かないときは開いたまま残し、最後のレポートをやり直す
					auto detail = input.terminal_detail(*terminal->second->pull_request_id);
					TestForumCandidate final_report;
					final_report.repo_origin = surface.repo_origin;
					final_report.pr_number = static_cast<double>(surface.pr_number);
					final_report.pull_request_id = *terminal->second->pull_request_id;
					final_report.title = detail.title.value_or("#" + std::to_string(surface.pr_number));
					final_report.head_branch = detail.head_ref.value_or(surface.head_branch.value_or("unknown"));
					final_report.head_sha = detail.head_sha.value_or(detail.review_report ? detail.review_report->head_sha : surface.head_sha);
					final_report.repo_root_path = surface.repo_root_path.value_or("");
					final_report.worktree_path = surface.worktree_path;
					final_report.check_status = detail.check_status.value_or(terminal->second->status);
					final_report.content_hash = "terminal";
					final_report.detail = std::move(detail);
					adapter.post_review_report(surface, final_report);
				}
				//閉じたスレッドには送れないので、終局の知らせを先に残す
				if (merged) adapter.post_merged(surface, *terminal->second);
				adapter.close(surface, reason);
				surfaces.close(surface.id, reason);
				result.closed += 1;
			});
			continue;
		}
		const auto& candidate = *found->second;
		if (has_changed_spawn_target(surface, candidate)) {
			isolate(key, [&] {
				adapter.close(surface, "spawn-target-updated");
				surfaces.close(surface.id, "spawn-target-updated");
				result.closed += 1;
			});
			continue;
		}
		//更新に失敗しても投稿は生きている (下の作成で同じ PR を二重に立てない)
		kept_keys.insert(key);
		//操作面は Test OK かつマージできる間だけ。それ以外になったら表示済みの操作面を外す
		if (surface.controls_message_id && !has_test_controls(candidate) && adapter.clear_controls) {
			isolate(key + ":clear-controls", [&] {
				adapter.clear_controls(surface);
				surfaces.clear_controls_message_id(surface.id);
			});
		}
		//操作面の導入前に立った投稿にも、保持する候補なら遅れて操作面を足す (受付中の行は描く直前の状態で描くのでボタンは出ない)
		if (!surface.controls_message_id && has_test_controls(candidate) && adapter.render) {
			isolate(key + ":controls", [&] { render_controls(surface.id); });
		}
		if (surface.content_hash != std::optional<std::string>(candidate.content_hash)) {
			isolate(key, [&] {
				adapter.update(surface, candidate);
				if (adapter.post_review_report) adapter.post_review_report(surface, candidate);
				if (is_announced_transition(surface.check_status, candidate.check_status)) {
					const auto latest = surfaces.find_open(surface.id);
					adapter.post_status_change(latest ? *latest : surface, candidate);
				}
				surfaces.update_content(surface.id, candidate.head_sha, candidate.content_hash, candidate.check_status);
				result.updated += 1;
			});
		}
	}
	for (const auto& candidate : candidates) {
		const auto key = pr_key(candidate.repo_origin, candidate.pr_number);
		if (kept_keys.contains(key)) continue;
		isolate(key, [&] {
			const auto thread_id = adapter.create(candidate);
			TestSurfaceCreate create;
			create.repo_origin = candidate.repo_origin;
			create.pr_number = row_number(candidate.pr_number);
			create.head_sha = candidate.head_sha;
			create.repo_root_path = candidate.repo_root_path;
			create.head_branch = candidate.head_branch;
			create.worktree_path = candidate.worktree_path;
			create.thread_id = thread_id;
			//決着済みの候補を初めて見た周期でも状態の知らせを出す。知らせに失敗したら指紋は空のままで、次の周期の編集で出し直す
			const auto row = surfaces.create(create);
			result.created += 1;
			if (adapter.post_review_report) adapter.post_review_report(row, candidate);
			if (is_announced_status(candidate.check_status)) adapter.post_status_change(row, candidate);
			surfaces.update_content(row.id, candidate.head_sha, candidate.content_hash, candidate.check_status);
			//操作面は Test OK かつマージできる候補だけ。失敗しても投稿は残り、次の周期に貼り直す
			if (has_test_controls(candidate) && adapter.render) isolate(key + ":controls", [&] { render_controls(row.id); });
		});
	}
	result.kept = shared::narrow<int>(kept_keys.size());
	return result;
}

} // namespace concordia::notify
