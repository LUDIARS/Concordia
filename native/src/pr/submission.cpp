// local PR の提出 (P7e)。説明は submission.hpp。
#include "pr/submission.hpp"

#include <lapilli/js_math.hpp>
#include <lapilli/process.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <filesystem>
#include <regex>
#include <set>

namespace concordia::pr {

using lapilli::json::Json;

namespace {

std::string trim(const std::string& text) { return lapilli::text::js_trim(text); }

//TS 版 /[぀-ヿ㐀-鿿]/ (ひらがな・カタカナ・CJK 統合漢字)
bool has_japanese(const std::string& text) {
	for (std::size_t i = 0; i < text.size();) {
		const auto c = static_cast<unsigned char>(text[i]);
		std::uint32_t cp = 0;
		std::size_t len = 1;
		if (c < 0x80) {
			cp = c;
		} else if ((c >> 5) == 0x6 && i + 1 < text.size()) {
			cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu);
			len = 2;
		} else if ((c >> 4) == 0xE && i + 2 < text.size()) {
			cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 6) |
				(static_cast<unsigned char>(text[i + 2]) & 0x3Fu);
			len = 3;
		} else if ((c >> 3) == 0x1E) {
			len = 4;
		}
		if ((cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x3400 && cp <= 0x9FFF)) return true;
		i += len;
	}
	return false;
}

std::string slice(const std::string& text, std::size_t end) { return lapilli::text::js_slice(text, 0, static_cast<long long>(end)); }

Json opt_json(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

//ログの PR 番号は JS と同じく整数なら整数で出す (10.0 と書かない)
Json pr_number_json(double number) {
	if (lapilli::js_math::js_is_safe_integer(number)) return Json(static_cast<std::int64_t>(number));
	return Json(number);
}

void info(const LocalPrSubmissionDeps& deps, const char* message, const Json& fields) {
	if (deps.log.info) deps.log.info(message, fields);
}

void warn(const LocalPrSubmissionDeps& deps, const char* message, const Json& fields) {
	if (deps.log.warn) deps.log.warn(message, fields);
}

LocalPrSubmissionResult skipped(std::string reason, std::optional<std::string> detail = std::nullopt) {
	LocalPrSubmissionResult out;
	out.reason = std::move(reason);
	out.detail = std::move(detail);
	return out;
}

//TS 版 reconcileInconclusiveSubmission
std::optional<LocalPrSummary> reconcile_inconclusive_submission(const std::optional<std::string>& repository, const std::string& branch,
	const std::function<std::vector<LocalPrSummary>()>& list_open) {
	if (!repository || repository->empty() || branch.empty()) return std::nullopt;
	std::vector<LocalPrSummary> pull_requests;
	try {
		pull_requests = list_open();
	} catch (const std::exception&) {
		return std::nullopt;
	}
	return find_open_local_pr_for_branch(repository, branch, pull_requests);
}

} // namespace

LocalPrPlan plan_local_pr_submission(const LocalPrPlanInput& input) {
	LocalPrPlan plan;
	const auto branch = input.branch ? trim(*input.branch) : std::string();
	if (branch.empty()) return {"skip", "no_branch", "", "", "", ""};
	const auto registration = find_registration(input.repository, input.registrations);
	if (!registration) return {"skip", "repository_not_registered", "", "", "", ""};
	if (lapilli::text::ascii_lower(branch) == lapilli::text::ascii_lower(registration->base_ref)) return {"skip", "on_base_branch", "", "", "", ""};
	if (!input.has_commits) return {"skip", "no_commits", "", "", "", ""};
	//同じブランチの open な local PR が既にあれば二重に出さない
	if (const auto duplicate = find_open_local_pr_for_branch(registration->repository, branch, input.open_pull_requests)) {
		if (duplicate->check_status == "failed" || duplicate->check_status == "action_required") {
			return {"retry", "", duplicate->id, "", "", ""};
		}
		if (input.fast_lane && duplicate->check_status == "queued" && input.session_id && !input.session_id->empty() &&
			duplicate->session_id == input.session_id) {
			return {"promote", "", duplicate->id, "", "", ""};
		}
		return {"skip", "already_open", "", "", "", ""};
	}
	return {"submit", "", "", registration->repository, branch, registration->base_ref};
}

Json local_pr_plan_json(const LocalPrPlan& plan) {
	if (plan.kind == "submit") {
		return Json{{"submit", true}, {"repository", plan.repository}, {"headRef", plan.head_ref}, {"baseRef", plan.base_ref}};
	}
	if (plan.kind == "retry") return Json{{"submit", false}, {"retry", true}, {"pullRequestId", plan.pull_request_id}};
	if (plan.kind == "promote") return Json{{"submit", false}, {"promote", true}, {"pullRequestId", plan.pull_request_id}};
	return Json{{"submit", false}, {"reason", plan.reason}};
}

PrDescription describe_local_pr(const std::vector<std::string>& commits, const std::optional<std::string>& session_id,
	const std::optional<std::string>& pr_content) {
	std::vector<std::string> subjects;
	for (const auto& line : commits) {
		auto subject = trim(line);
		if (!subject.empty()) subjects.push_back(std::move(subject));
	}
	const std::string subject_title = subjects.empty() ? "ローカルブランチの審査" : subjects.front();
	//Revisor は題にも日本語を求める。英語だけの件名はそのまま送らない
	const auto truncated = slice(subject_title, kMaxPrTitleLength);
	PrDescription out;
	out.title = slice(has_japanese(truncated) ? truncated : "変更: " + subject_title, kMaxPrTitleLength);
	const auto authored = pr_content ? trim(*pr_content) : std::string();
	if (!authored.empty()) {
		out.body = slice(authored, kMaxPrContentLength);
		return out;
	}
	std::vector<std::string> lines;
	lines.push_back(session_id && !session_id->empty() ? "Concordia session `" + *session_id + "` の作業ブランチを自動提出しました。"
													   : "ブランチ直指定 (direct) で提出しました。審査結果は共有チャット通知で確認してください。");
	lines.emplace_back("");
	lines.emplace_back("## 実装内容");
	lines.emplace_back(subjects.empty() ? "コミット件名を取得できなかったため、変更内容は差分を参照してください。"
										: "このブランチに含まれるコミットは以下のとおりです。");
	for (const auto& subject : subjects) lines.push_back("- " + subject);
	lines.emplace_back("");
	lines.emplace_back("## 受け入れ条件");
	lines.emplace_back("- Revisor の審査ゲート (登録テスト・情報漏洩・Anatomia・セキュリティ) を通過すること。");
	lines.emplace_back("- 上記コミットの範囲を超える変更を含まないこと。");
	for (std::size_t i = 0; i < lines.size(); ++i) out.body += (i ? "\n" : "") + lines[i];
	return out;
}

bool is_inconclusive_submission_error(const std::exception& error) {
	//接続先を解決できず送っていない失敗は結果が確定している
	if (const auto* request = dynamic_cast<const RevisorRequestError*>(&error); request && request->reason() == "lookup_failed") return false;
	const std::string message = error.what();
	static const std::regex status_failure(R"(failed \(\d{3}\))");
	if (std::regex_search(message, status_failure)) return false;
	static const std::regex inconclusive(R"(abort|timeout|timed out|ECONNRESET|ECONNREFUSED|socket hang up|fetch failed)", std::regex::icase);
	return std::regex_search(message, inconclusive);
}

Json local_pr_submission_json(const LocalPrSubmissionResult& result) {
	if (result.submitted && result.pull_request) return Json{{"submitted", true}, {"pullRequest", local_pr_summary_json(*result.pull_request)}};
	if (result.resubmitted && result.pull_request) {
		return Json{{"submitted", false}, {"resubmitted", true}, {"pullRequest", local_pr_summary_json(*result.pull_request)}};
	}
	Json out{{"submitted", false}, {"reason", result.reason}};
	if (result.detail) out["detail"] = *result.detail;
	return out;
}

LocalPrSubmissionResult submit_local_pr(const LocalPrSubmissionDeps& deps, const LocalPrSubmissionRequest& request) {
	const auto report = [&](const LocalPrSummary& pull_request) {
		if (pull_request.status != "open" || !deps.on_review_submitted) return;
		//補助の知らせ。提出と審査の状態は変えない
		try {
			deps.on_review_submitted(pull_request, request.repo_path);
		} catch (const std::exception&) {
			warn(deps, "review submission notice failed", Json{{"local_pr_id", pull_request.id}});
		}
	};
	const Json who{{"session_id", opt_json(request.session_id)}, {"repository", opt_json(request.repository)}, {"branch", opt_json(request.branch)}};
	bool attempted = false;
	try {
		if (request.fast_lane && (!request.session_id || request.session_id->empty())) {
			return skipped("error", "fast lane requires a Concordia session");
		}
		const auto registrations = deps.revisor.list_repositories();
		const auto registration = find_registration(request.repository, registrations);
		const auto branch = request.branch ? trim(*request.branch) : std::string();
		//二重提出の照合は提出先リポジトリの open PR だけで足りる (CC-RV-OPEN-LIST-01)
		const auto commits = registration && !branch.empty()
			? deps.list_branch_commits(request.repo_path, registration->base_ref, branch)
			: std::vector<std::string>{};
		const auto open = registration ? deps.revisor.list_local_pull_requests(registration->repository) : std::vector<LocalPrSummary>{};
		const auto plan = plan_local_pr_submission({request.repository, request.branch, request.session_id, registrations, open,
			!commits.empty(), request.fast_lane});
		if (plan.kind == "retry") {
			auto pull_request = deps.revisor.retry(plan.pull_request_id, request.session_id);
			if (request.fast_lane && request.session_id && !request.session_id->empty() && pull_request.session_id == request.session_id) {
				pull_request = deps.revisor.promote(pull_request.id, *request.session_id);
			}
			Json fields = who;
			fields["local_pr_id"] = pull_request.id;
			fields["local_pr_number"] = pr_number_json(pull_request.number);
			info(deps, "resubmitted local PR for review", fields);
			report(pull_request);
			LocalPrSubmissionResult out;
			out.resubmitted = true;
			out.pull_request = std::move(pull_request);
			return out;
		}
		if (plan.kind == "promote") {
			if (!request.session_id || request.session_id->empty()) return skipped("error", "fast lane requires a Concordia session");
			auto pull_request = deps.revisor.promote(plan.pull_request_id, *request.session_id);
			info(deps, "promoted queued local PR to fast lane",
				Json{{"session_id", *request.session_id}, {"local_pr_id", pull_request.id}, {"local_pr_number", pr_number_json(pull_request.number)}});
			LocalPrSubmissionResult out;
			out.resubmitted = true;
			out.pull_request = std::move(pull_request);
			return out;
		}
		if (plan.kind == "skip") {
			Json fields = who;
			fields["reason"] = plan.reason;
			info(deps, "local PR submission skipped", fields);
			return skipped(plan.reason);
		}
		const auto description = describe_local_pr(commits, request.session_id, request.pr_content);
		attempted = true;
		SubmitLocalPrInput input;
		input.repository = plan.repository;
		input.title = description.title;
		input.body = description.body;
		input.author = "concordia";
		if (request.session_id && !request.session_id->empty()) input.session_id = request.session_id;
		input.head_ref = plan.head_ref;
		input.base_ref = plan.base_ref;
		input.fast_lane = request.fast_lane;
		auto pull_request = deps.revisor.submit(input);
		info(deps, "submitted local PR for review",
			Json{{"session_id", opt_json(request.session_id)}, {"repository", plan.repository}, {"branch", plan.head_ref},
				{"local_pr_id", pull_request.id}, {"local_pr_number", pr_number_json(pull_request.number)}});
		report(pull_request);
		LocalPrSubmissionResult out;
		out.submitted = true;
		out.pull_request = std::move(pull_request);
		return out;
	} catch (const std::exception& error) {
		const std::string detail = error.what();
		//結果の分からない失敗は「出せなかった」とは限らない。Revisor に PR ができていないかを確かめてから返す
		if (attempted && is_inconclusive_submission_error(error)) {
			const auto reconciled = reconcile_inconclusive_submission(request.repository, request.branch ? trim(*request.branch) : "",
				[&] { return deps.revisor.list_local_pull_requests(request.repository); });
			if (reconciled) {
				Json fields = who;
				fields["local_pr_id"] = reconciled->id;
				fields["local_pr_number"] = pr_number_json(reconciled->number);
				info(deps, "local PR submission response was lost but the PR exists; reporting it as submitted", fields);
				report(*reconciled);
				LocalPrSubmissionResult out;
				out.submitted = true;
				out.pull_request = *reconciled;
				return out;
			}
		}
		Json fields = who;
		fields["err"] = detail;
		warn(deps, "local PR submission failed", fields);
		return skipped("error", detail);
	}
}

GitRun git_cli_runner(std::chrono::milliseconds timeout) {
	return [timeout](const std::string& cwd, const std::vector<std::string>& args) {
		lapilli::process::Spec spec;
		spec.argv = {"git", "-C", cwd};
		spec.argv.insert(spec.argv.end(), args.begin(), args.end());
		spec.timeout = timeout;
		spec.max_stdout = 64u << 10;
		spec.max_stderr = 16u << 10;
		spec.stderr_tail_only = true;
		const auto result = lapilli::process::run(spec);
		if (result.spawn_error) throw std::runtime_error("spawn git failed");
		if (result.timed_out) throw std::runtime_error("git timed out after " + std::to_string(timeout.count()) + "ms");
		if (result.output_overflow) throw std::runtime_error("git output exceeded the limit");
		if (result.exit_code != 0) throw std::runtime_error("Command failed: git " + (args.empty() ? std::string() : args.front()));
		return trim(result.out);
	};
}

bool is_safe_git_ref(const std::string& ref) {
	if (ref.empty() || ref.front() == '-') return false;
	for (const char c : ref) {
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v' || c == '~' || c == '^' || c == ':' || c == '?' ||
			c == '*' || c == '[' || c == '\\') {
			return false;
		}
	}
	//JS の \s は U+00A0 などの空白も含む。ブランチ名に入ることは無いが、念のため同じく断る
	return lapilli::text::js_trim(ref).size() == ref.size() && ref.find("\xC2\xA0") == std::string::npos &&
		ref.find("\xE3\x80\x80") == std::string::npos;
}

std::vector<std::string> list_branch_commits(const GitRun& git, const std::string& repo_path, const std::string& base_ref,
	const std::string& branch) {
	if (!is_safe_git_ref(base_ref) || !is_safe_git_ref(branch)) {
		throw std::runtime_error("unsafe git ref: " + Json{{"baseRef", base_ref}, {"branch", branch}}.dump());
	}
	//base..branch は「branch にだけあるコミット」。末尾の -- で revision と確定させる
	const auto out = git(repo_path, {"log", "--no-merges", "--max-count=50", "--pretty=format:%s", base_ref + ".." + branch, "--"});
	std::vector<std::string> subjects;
	std::size_t start = 0;
	while (start <= out.size()) {
		auto end = out.find('\n', start);
		if (end == std::string::npos) end = out.size();
		auto line = trim(out.substr(start, end - start));
		if (!line.empty()) subjects.push_back(std::move(line));
		start = end + 1;
	}
	return subjects;
}

std::vector<std::string> dedupe_workspace_roots(const std::vector<std::string>& roots) {
	std::set<std::string> seen;
	std::vector<std::string> out;
	static const std::regex drive(R"(^[A-Za-z]:/)");
	for (const auto& root : roots) {
		const auto trimmed = trim(root);
		if (trimmed.empty()) continue;
		auto normalized = trimmed;
		std::replace(normalized.begin(), normalized.end(), '\\', '/');
		while (!normalized.empty() && normalized.back() == '/') normalized.pop_back();
		const auto key = std::regex_search(normalized, drive) || normalized.rfind("//", 0) == 0 ? lapilli::text::ascii_lower(normalized) : normalized;
		if (!seen.insert(key).second) continue;
		out.push_back(trimmed);
	}
	return out;
}

std::vector<std::string> clean_workspace_roots(const std::vector<std::string>& roots) {
	std::set<std::string> seen;
	std::vector<std::string> out;
	for (const auto& root : roots) {
		const auto trimmed = trim(root);
		if (trimmed.empty()) continue;
		auto key = trimmed;
		std::replace(key.begin(), key.end(), '\\', '/');
		while (!key.empty() && key.back() == '/') key.pop_back();
		if (!seen.insert(lapilli::text::ascii_lower(key)).second) continue;
		out.push_back(trimmed);
	}
	return out;
}

std::vector<std::string> resolve_workspace_roots(lapilli::sqlite::Database* db, const std::function<std::optional<std::string>(const char*)>& env) {
	if (db && !db->table_columns("schema_meta").empty()) {
		const auto read = [db](const char* key) -> std::optional<std::string> {
			auto statement = db->prepare("SELECT value FROM schema_meta WHERE key = ?");
			statement.bind_all(std::string(key));
			return statement.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); });
		};
		if (const auto array = read("admin.workspace_roots")) {
			std::vector<std::string> parsed;
			if (const auto json = lapilli::json::try_parse(*array); json && json->is_array()) {
				for (const auto& item : *json) {
					if (item.is_string()) parsed.push_back(item.get<std::string>());
				}
			}
			auto roots = clean_workspace_roots(parsed);
			if (!roots.empty()) return roots;
		}
		if (const auto legacy = read("admin.workspace_root"); legacy && !trim(*legacy).empty()) return {trim(*legacy)};
	}
	std::vector<std::string> defaults;
	const auto value = [&env](const char* name) { return env ? env(name).value_or("") : std::string(); };
	defaults.push_back(value("CONCORDIA_WORKSPACE_ROOT"));
	const auto extra = value("CONCORDIA_WORKSPACE_ROOTS");
	std::size_t start = 0;
	while (start <= extra.size()) {
		auto end = extra.find(';', start);
		if (end == std::string::npos) end = extra.size();
		defaults.push_back(extra.substr(start, end - start));
		start = end + 1;
	}
	defaults.push_back(value("LUDIARS_ROOT"));
	return clean_workspace_roots(dedupe_workspace_roots(defaults));
}

bool is_within_workspace(const std::string& path, const std::vector<std::string>& roots) {
	std::error_code error;
	const auto candidate = std::filesystem::canonical(path, error);
	if (error) return false;
	for (const auto& root : roots) {
		std::error_code root_error;
		const auto workspace = std::filesystem::canonical(root, root_error);
		if (root_error) continue;
		const auto relative = candidate.lexically_relative(workspace);
		const auto text = relative.generic_string();
		if (!relative.empty() && text != ".." && text.rfind("../", 0) != 0 && !relative.is_absolute()) return true;
	}
	return false;
}

bool is_acceptance_source(const std::string& path) {
	static const std::regex source(R"(\.(?:[cm]?[jt]sx?|py|cs|go|rs|java)$)", std::regex::icase);
	static const std::regex excluded(R"((?:^|/)(?:tests?|spec|contracts)/|\.(?:test|spec|contract)\.[^/]+$)", std::regex::icase);
	return std::regex_search(path, source) && !std::regex_search(path, excluded);
}

std::optional<std::string> code_acceptance_gap(const GitRun& git, const std::string& repo_path, const std::optional<std::string>& expected_branch) {
	static const std::string unavailable = "Changed files or acceptance evidence unavailable";
	try {
		const auto top = git(repo_path, {"rev-parse", "--show-toplevel"});
		if (expected_branch && git(top, {"branch", "--show-current"}) != *expected_branch) return unavailable;
		const auto changed = git(top, {"diff", "--name-only", "--diff-filter=ACMR", "-z", "main", "--"});
		const auto untracked = git(top, {"ls-files", "--others", "--exclude-standard", "-z"});
		const auto text = changed + std::string(1, '\0') + untracked;
		std::size_t start = 0;
		while (start < text.size()) {
			auto end = text.find('\0', start);
			if (end == std::string::npos) end = text.size();
			if (end > start && is_acceptance_source(text.substr(start, end - start))) return unavailable;
			start = end + 1;
		}
		return std::nullopt;
	} catch (const std::exception&) {
		return unavailable;
	}
}

LocalPrSubmissionResult submit_direct_local_pr(const DirectLocalPrDeps& deps, const DirectLocalPrRequest& request) {
	const auto session_id = request.session_id ? trim(*request.session_id) : std::string();
	if (request.fast_lane && session_id.empty()) return skipped("error", "fast lane requires a Concordia session");
	const auto requested = trim(request.repo_path);
	if (requested.empty() || !std::filesystem::path(requested).is_absolute()) return skipped("error", "repo_path must be an absolute path");
	if (!is_within_workspace(requested, deps.workspace_roots ? deps.workspace_roots() : std::vector<std::string>{})) {
		return skipped("error", "repo_path is outside the configured workspace roots");
	}
	const auto git = deps.git ? deps.git : git_cli_runner();
	std::string repo_path;
	std::optional<std::string> repository;
	try {
		repo_path = std::filesystem::absolute(git(requested, {"rev-parse", "--show-toplevel"})).lexically_normal().string();
		try {
			repository = git(repo_path, {"remote", "get-url", "origin"});
		} catch (const std::exception&) {
			repository.reset();
		}
	} catch (const std::exception& error) {
		warn(deps.submission, "direct local PR repo resolution failed", Json{{"repo_path", requested}, {"err", error.what()}});
		return skipped("error", "repo_path is not a git repository");
	}
	auto branch = request.branch ? trim(*request.branch) : std::string();
	if (!branch.empty()) {
		if (!is_safe_git_ref(branch)) return skipped("error", "branch contains unsafe characters");
		//実在しないブランチは判断の前で止める (no_commits などの紛らわしい理由にしない)
		bool exists = true;
		try {
			git(repo_path, {"rev-parse", "--verify", "--quiet", "refs/heads/" + branch});
		} catch (const std::exception&) {
			exists = false;
		}
		if (!exists) return skipped("error", "branch '" + branch + "' does not exist in " + repo_path);
	} else {
		try {
			branch = git(repo_path, {"branch", "--show-current"});
		} catch (const std::exception&) {
			branch.clear();
		}
	}
	//TS 版 bootstrap の inspectCodeAcceptance (受け入れの証拠を求めるプロジェクトは、確かめられなければ止める)
	if (deps.acceptance_gap) {
		if (const auto gap = deps.acceptance_gap(repo_path, repository)) return skipped("error", "code_acceptance_incomplete: " + *gap);
	}
	LocalPrSubmissionRequest submission;
	if (!session_id.empty()) submission.session_id = session_id;
	submission.repo_path = repo_path;
	submission.repository = repository;
	if (!branch.empty()) submission.branch = branch;
	if (request.pr_content && !trim(*request.pr_content).empty()) submission.pr_content = trim(*request.pr_content);
	submission.fast_lane = request.fast_lane;
	return submit_local_pr(deps.submission, submission);
}

} // namespace concordia::pr
