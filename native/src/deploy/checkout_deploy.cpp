// Domain: checkout-published-deploy
// checkout が前に進んだリポのビルドと再起動 (P7g)。説明は checkout_deploy.hpp。
#include "deploy/checkout_deploy.hpp"

#include "pr/notices.hpp"

#include <lapilli/text.hpp>

namespace concordia::deploy {

using lapilli::json::Json;

namespace {

DeployOutcome skipped(const std::string& reason, std::optional<std::string> repository, std::optional<std::string> service_code) {
	DeployOutcome out;
	out.kind = "skipped";
	out.reason = reason;
	out.repository = std::move(repository);
	out.service_code = std::move(service_code);
	return out;
}

DeployOutcome failed(const std::string& stage, const std::string& repository, const std::string& service_code, std::string detail) {
	DeployOutcome out;
	out.kind = "failed";
	out.stage = stage;
	out.repository = repository;
	out.service_code = service_code;
	out.detail = std::move(detail);
	return out;
}

std::string skip_text(const std::string& reason) {
	if (reason == "no_repository") return "通知から対象リポジトリを特定できなかった";
	if (reason == "no_service") return "Excubitor 登録のサービスが無い";
	if (reason == "no_main_clone") return "本体クローンが見つからない (worktree からは起動しない)";
	return "別セッションが同じサービスをテスト中 (testing claim)";
}

} // namespace

Json deploy_outcome_json(const DeployOutcome& outcome) {
	const auto nullable = [](const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); };
	if (outcome.kind == "skipped") {
		return Json{{"kind", "skipped"}, {"reason", outcome.reason}, {"repository", nullable(outcome.repository)},
			{"serviceCode", nullable(outcome.service_code)}};
	}
	if (outcome.kind == "deployed") {
		return Json{{"kind", "deployed"}, {"repository", nullable(outcome.repository)}, {"serviceCode", nullable(outcome.service_code)},
			{"built", outcome.built}};
	}
	if (outcome.kind == "stopped") return Json{{"kind", "stopped"}, {"repository", nullable(outcome.repository)}, {"serviceCode", nullable(outcome.service_code)}};
	return Json{{"kind", "failed"}, {"stage", outcome.stage}, {"repository", nullable(outcome.repository)}, {"serviceCode", nullable(outcome.service_code)},
		{"detail", outcome.detail}};
}

std::string describe_deploy_outcome(const DeployOutcome& outcome) {
	const auto target = outcome.repository.value_or("対象不明");
	if (outcome.kind == "skipped") return "checkout 前進 (" + target + "): deploy を実行しませんでした — " + skip_text(outcome.reason);
	if (outcome.kind == "deployed") {
		return "checkout 前進 (" + target + "): " + (outcome.built ? "build → " : "build 不要 → ") + outcome.service_code.value_or("") +
			" を Excubitor 経由で再起動しました";
	}
	const std::string stage = outcome.stage == "build" ? "build" : "Excubitor 経由の再起動";
	return "checkout 前進 (" + target + "): " + stage + "に失敗しました (" + outcome.service_code.value_or("") + ")。 " +
		"マージと checkout 前進は成立したままです。 " + "理由: " + outcome.detail;
}

bool is_quiet_outcome(const DeployOutcome& outcome) {
	return outcome.kind == "skipped" && (outcome.reason == "no_service" || outcome.reason == "no_repository");
}

std::string deploy_claim_note(const std::string& repo_name, const std::optional<std::string>& sha) {
	const auto at = sha ? " (" + lapilli::text::js_slice(*sha, 0, 12) + ")" : std::string();
	return "checkout 前進の自動 deploy: " + repo_name + at + " build → restart";
}

CheckoutDeployer::CheckoutDeployer(CheckoutDeployDeps deps) : deps_(std::move(deps)) {}

std::shared_ptr<std::mutex> CheckoutDeployer::lock_for(const std::string& service_code) {
	const std::lock_guard lock(locks_mutex_);
	auto& slot = locks_[service_code];
	if (!slot) slot = std::make_shared<std::mutex>();
	return slot;
}

DeployOutcome CheckoutDeployer::deploy(const CheckoutDeployInput& input) {
	if (!input.repository) return skipped("no_repository", std::nullopt, std::nullopt);
	//リポの指定は知らせの本文から来る (外から来た値)。この後パスの 1 片になるので、全部の片が安全な名前でなければ deploy しない
	if (!release::is_safe_repo_origin(*input.repository)) return skipped("no_repository", std::nullopt, std::nullopt);
	const auto repo_name = release::repo_name_from_origin(*input.repository);
	if (!release::is_safe_repo_name(repo_name)) return skipped("no_repository", std::nullopt, std::nullopt);
	std::optional<std::string> service_code;
	try {
		if (deps_.resolve_service_code) service_code = deps_.resolve_service_code(repo_name);
	} catch (const std::exception&) {
		service_code.reset();
	}
	if (!service_code || service_code->empty()) return skipped("no_service", repo_name, std::nullopt);
	const auto main_clone = release::resolve_clone_paths(repo_name, deps_.workspace_roots ? deps_.workspace_roots() : std::vector<std::string>{}).main;
	if (!main_clone) return skipped("no_main_clone", repo_name, service_code);
	//同じサービスへの deploy は 1 本ずつ (別々の sha が続けて降りてきても build と claim を重ねない)
	const auto lock = lock_for(*service_code);
	const std::lock_guard guard(*lock);
	return run(*input.repository, repo_name, *service_code, *main_clone, input.sha);
}

DeployOutcome CheckoutDeployer::run(const std::string& repository, const std::string& repo_name, const std::string& service_code, const std::string& main_clone,
	const std::optional<std::string>& sha) {
	const auto now_sec = [this] { return (deps_.now_ms ? deps_.now_ms() : 0) / 1000; };
	//claim は一報だが、再起動は他の起動テストを巻き込む。ぶつかっている間は自動の deploy を見送り、人の手順に任せる
	if (deps_.claims) {
		const auto claimed = deps_.claims->claim(service_code, kDeployClaimSessionId, std::nullopt, deploy_claim_note(repo_name, sha), now_sec());
		if (!claimed.conflicts.empty()) {
			deps_.claims->release(kDeployClaimSessionId, service_code, now_sec());
			return skipped("claim_conflict", repo_name, service_code);
		}
	}
	struct Release {
		CheckoutDeployer& self;
		const std::string& service;
		std::function<std::int64_t()> now;
		~Release() {
			if (!self.deps_.claims) return;
			try {
				self.deps_.claims->release(kDeployClaimSessionId, service, now());
			} catch (const std::exception&) {
			}
		}
	} release_guard{*this, service_code, std::function<std::int64_t()>(now_sec)};
	release::BuildResult build;
	try {
		build = deps_.build ? deps_.build(main_clone) : release::BuildResult{true, false, std::nullopt};
	} catch (const std::exception& error) {
		build = release::BuildResult{false, true, std::string(error.what())};
	}
	if (!build.ok) return failed("build", repo_name, service_code, build.error.value_or("build failed"));
	if (deps_.work) {
		//控えは、頼む前に書く。sha と repository は、続きのときに待ちの列と突き合わせる
		const auto work = deps_.work->open(excubitor::kCheckoutDeployWork,
			Json{{"repository", repository}, {"sha", sha ? Json(*sha) : Json(nullptr)}, {"service", service_code}, {"built", build.ran}});
		return restart(work, repo_name, service_code, build.ran);
	}
	RestartResult control;
	try {
		control = deps_.restart(service_code);
	} catch (const std::exception& error) {
		control = RestartResult{false, std::string(error.what()), Json(nullptr)};
	}
	if (!control.ok) {
		auto detail = lapilli::text::js_trim(control.stderr_text.value_or(""));
		if (detail.empty()) {
			const auto code = control.exit_code && !control.exit_code->is_null()
				? (control.exit_code->is_number() ? lapilli::json::number_to_js_string(control.exit_code->get<double>()) : control.exit_code->dump())
				: std::string("unknown");
			detail = "exit_code=" + code;
		}
		return failed("restart", repo_name, service_code, lapilli::text::js_slice(detail, -500));
	}
	DeployOutcome out;
	out.kind = "deployed";
	out.repository = repo_name;
	out.service_code = service_code;
	out.built = build.ran;
	return out;
}

DeployOutcome CheckoutDeployer::restart(const std::string& work, const std::string& repo_name, const std::string& service_code, bool built) {
	excubitor::WorkResult result;
	try {
		result = deps_.work->operate(work, {.step = "restart", .code = service_code, .action = excubitor::ServiceAction::restart, .built = built});
	} catch (const std::exception& error) {
		//控えを書けない。頼みが届いているかもしれない
		result.end = excubitor::WorkEnd::unknown;
		result.reason = "頼んだ結果を控えられませんでした: " + std::string(error.what());
	}
	DeployOutcome out;
	out.repository = repo_name;
	out.service_code = service_code;
	if (result.end == excubitor::WorkEnd::stopped) {
		out.kind = "stopped";
		return out;
	}
	deps_.work->close(work);
	if (result.end != excubitor::WorkEnd::succeeded) return failed("restart", repo_name, service_code, lapilli::text::js_slice(result.reason, -500));
	out.kind = "deployed";
	out.built = built;
	return out;
}

std::optional<CheckoutDeployer::Resumed> CheckoutDeployer::resume(const excubitor::Work& work) {
	if (work.kind != excubitor::kCheckoutDeployWork) return std::nullopt;
	const auto text = [&work](const char* key) {
		const auto found = work.input.find(key);
		return found != work.input.end() && found->is_string() ? std::optional<std::string>(found->get<std::string>()) : std::nullopt;
	};
	Resumed out;
	out.input = {text("repository"), text("sha")};
	const auto service_code = text("service").value_or("");
	const auto lock = lock_for(service_code);
	const std::lock_guard guard(*lock);
	//ビルドは終わっているので、まだ頼んでいなくても続けてよい
	out.outcome = restart(work.id, release::repo_name_from_origin(out.input.repository.value_or("")), service_code, work.input.value("built", false));
	return out;
}

CheckoutNoticeWatch::CheckoutNoticeWatch(std::function<std::int64_t()> now_ms) : now_ms_(std::move(now_ms)) {}

std::optional<CheckoutDeployInput> CheckoutNoticeWatch::accept(const std::string& text) {
	const auto notice = pr::parse_checkout_published_notice(text);
	if (!notice) return std::nullopt;
	const auto now = now_ms_();
	//抑止の鍵は「同じ前進」を指せるときだけ立てる。sha も PR 番号も読めない知らせを repo だけで畳むと、別々の前進が落ちる
	std::optional<std::string> identity = notice->sha;
	if (!identity && notice->pr_number) identity = "pr-" + std::to_string(*notice->pr_number);
	const std::lock_guard lock(mutex_);
	if (identity) {
		const auto key = notice->repository.value_or("?") + "@" + *identity;
		const auto it = seen_.find(key);
		if (it != seen_.end() && now - it->second < kCheckoutDedupeWindowMs) return std::nullopt;
		seen_[key] = now;
	}
	for (auto it = seen_.begin(); it != seen_.end();) {
		if (now - it->second >= kCheckoutDedupeWindowMs) {
			it = seen_.erase(it);
		} else {
			++it;
		}
	}
	return CheckoutDeployInput{notice->repository, notice->sha};
}

} // namespace concordia::deploy
