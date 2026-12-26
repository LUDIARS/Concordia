// Domain: governance
// local PR のマージと取り下げの判断 (P7e)。説明は merge.hpp。
#include "pr/merge.hpp"

#include "pr/normalize.hpp"
#include "pr/revisor_work.hpp"
#include "shared/repo_origin.hpp"

#include <lapilli/text.hpp>

#include <regex>

namespace concordia::pr {

using lapilli::json::Json;

namespace {

bool is_merge_owner_repo(const std::string& value) {
	if (!is_owner_repo(value)) return false;
	const auto slash = value.find('/');
	const auto owner = value.substr(0, slash);
	const auto name = value.substr(slash + 1);
	return owner != "." && owner != ".." && name != "." && name != "..";
}

void emit(const LocalPrActionDeps& deps, const char* level, const char* message, const Json& fields) {
	if (deps.log) deps.log(level, message, fields);
}

Json opt_json(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

} // namespace

std::optional<std::string> normalize_merge_project(const std::optional<std::string>& repository) {
	const auto raw = repository ? lapilli::text::js_trim(*repository) : std::string();
	if (raw.empty()) return std::nullopt;
	static const std::regex https(R"(^https?://github\.com/)", std::regex::icase);
	static const std::regex ssh(R"(^git@github\.com:)", std::regex::icase);
	if (!is_merge_owner_repo(raw) && !std::regex_search(raw, https) && !std::regex_search(raw, ssh)) return std::nullopt;
	const auto normalized = shared::normalize_repo_origin(raw);
	if (!is_merge_owner_repo(normalized)) return std::nullopt;
	return normalized;
}

ProjectMergeAuthorization decide_project_merge_authorization(const std::optional<std::string>& local_pr_repository,
	const std::function<bool(const std::string&)>& is_registered_project, const std::function<bool(const std::string&)>& is_team_repo) {
	ProjectMergeAuthorization out;
	const auto project = normalize_merge_project(local_pr_repository);
	if (!project) {
		out.reason = "local_pr_repo_unknown";
		out.detail = "対象 local PR のリポジトリを Revisor から解決できませんでした。";
		return out;
	}
	if (is_registered_project && is_registered_project(*project)) {
		out.allowed = true;
		out.project = *project;
		out.via = "project_codes";
		return out;
	}
	if (is_team_repo && is_team_repo(*project)) {
		out.allowed = true;
		out.project = *project;
		out.via = "team_repos";
		return out;
	}
	out.reason = "project_not_registered";
	out.detail = *project +
		" は Concordia の管理下にあるプロジェクトとして登録されていません。 /projects でプロジェクトコードに repo_origin を登録するか、 team に repo を割り当ててからマージしてください。";
	return out;
}

std::optional<LocalPrTarget> find_local_pr_by_id(const std::function<std::optional<LocalPrTarget>(const std::string&)>& get_local_pr,
	const std::string& id) {
	if (!get_local_pr) return std::nullopt;
	try {
		auto target = get_local_pr(id);
		if (target && target->id == id) return target;
		return std::nullopt;
	} catch (const std::exception&) {
		return std::nullopt;
	}
}

bool is_already_merged(const std::function<std::optional<LocalPrTarget>(const std::string&)>& get_local_pr, const std::string& id) {
	const auto pr = find_local_pr_by_id(get_local_pr, id);
	return pr && pr->status == "merged";
}

std::optional<std::string> normalize_close_reason(const Json& reason) {
	if (!reason.is_string()) return std::nullopt;
	const auto trimmed = lapilli::text::js_trim(reason.get<std::string>());
	if (trimmed.empty()) return std::nullopt;
	return lapilli::text::js_slice(trimmed, 0, static_cast<long long>(kMaxCloseReasonLength));
}

LocalPrActionResult run_local_pr_merge(const LocalPrActionDeps& deps, const std::string& local_pr_id, const LocalPrRequester& requester,
	const std::optional<std::string>& session_id) {
	//どの project の PR かは Revisor が正本。管理集合 (project_codes / team_repos) は運用側が登録したもの
	const auto target = find_local_pr_by_id(deps.get_local_pr, local_pr_id);
	const auto scope = decide_project_merge_authorization(target ? std::optional<std::string>(target->repository) : std::nullopt,
		deps.is_registered_project, deps.is_team_repo);
	if (!scope.allowed) {
		emit(deps, "warn", "local PR merge refused: the target project is not managed by Concordia",
			Json{{"local_pr_id", local_pr_id}, {"session_id", opt_json(session_id)}, {"actor", requester.actor}, {"reason", scope.reason}});
		return {403, Json{{"error", "merge_project_scope_denied"}, {"reason", scope.reason}, {"detail", scope.detail}}};
	}
	const auto merged = [&](const char* outcome) {
		emit(deps, "info", "local PR merge request completed with requester authorization",
			Json{{"local_pr_id", local_pr_id}, {"session_id", opt_json(session_id)}, {"outcome", outcome}, {"project", scope.project},
				{"project_registered_via", scope.via}, {"authorizer", Json{{"actor", requester.actor}}}});
		Json body = Json::object();
		body["merged"] = true;
		body["local_pr_id"] = local_pr_id;
		if (std::string(outcome) == "already_merged") body["already_merged"] = true;
		if (std::string(outcome) == "timed_out") body["timed_out"] = true;
		return LocalPrActionResult{200, body};
	};
	//要求を出す前に実状態を読む (Test OK の時点で auto-merge が済んでいることがある)
	if (is_already_merged(deps.get_local_pr, local_pr_id)) {
		emit(deps, "info", "local PR was already merged; skipping merge request",
			Json{{"local_pr_id", local_pr_id}, {"session_id", opt_json(session_id)}});
		return merged("already_merged");
	}
	try {
		deps.merge(local_pr_id);
	} catch (const std::exception& error) {
		const auto failure = classify_merge_failure(&error);
		if (failure.reason == MergeFailureReason::already_merged) return merged("already_merged");
		//打ち切りは「結果不明」。実状態を読み直してから確定させる
		if (failure.reason == MergeFailureReason::timeout && is_already_merged(deps.get_local_pr, local_pr_id)) {
			emit(deps, "info", "local PR merge timed out on the client but Revisor completed it",
				Json{{"local_pr_id", local_pr_id}, {"session_id", opt_json(session_id)}});
			return merged("timed_out");
		}
		//待つのをやめただけで、Revisor は続けている (サービス間の通信で頼んだとき)。終わりは管制チャンネルに出る
		if (const auto* continues = dynamic_cast<const RevisorWorkContinues*>(&error)) {
			emit(deps, "info", "local PR merge is still running in Revisor", Json{{"local_pr_id", local_pr_id}, {"session_id", opt_json(session_id)}});
			return {202, Json{{"merged", false}, {"pending", true}, {"local_pr_id", local_pr_id}, {"detail", continues->what()}}};
		}
		//生の失敗の文は credentials・endpoint・パスを含み得るので、分類にだけ使い応答にもログにも残さない
		const auto* merge_error = dynamic_cast<const RevisorMergeError*>(&error);
		emit(deps, "warn", "local PR merge failed",
			Json{{"local_pr_id", local_pr_id}, {"session_id", opt_json(session_id)}, {"reason", merge_failure_reason_name(failure.reason)},
				{"revisor_status", merge_error && merge_error->status() ? Json(*merge_error->status()) : Json(nullptr)},
				{"timed_out", merge_error != nullptr && merge_error->timed_out()},
				{"error_type", merge_error ? "RevisorMergeError" : "Error"}});
		return {502, Json{{"error", "local_pr_merge_failed"}, {"reason", merge_failure_reason_name(failure.reason)}, {"detail", failure.detail}}};
	}
	return merged("merged");
}

LocalPrActionResult run_local_pr_close(const LocalPrActionDeps& deps, const std::string& local_pr_id, const LocalPrRequester& requester,
	const std::optional<std::string>& session_id, const std::optional<std::string>& reason) {
	//Revisor は理由の無い取り下げを必ず断る。送る前に、何が足りないかを返す (C++ 版だけの違い)
	if (!reason || reason->empty()) {
		return {400, Json{{"error", "close_reason_required"}, {"detail", "取り下げの理由 (reason) を入れてください。"}}};
	}
	try {
		deps.close(local_pr_id, reason);
	} catch (const std::exception& error) {
		//Revisor の生の失敗の文は endpoint・設定を含み得るので返さない。code が付いていれば、その理由の名前だけを足す
		Json body{{"error", "local_pr_close_failed"}, {"detail", "Revisor local PR close failed"}};
		if (const auto* failure = dynamic_cast<const RevisorMergeError*>(&error)) {
			if (const auto why = reason_from_code(*failure)) body["reason"] = merge_failure_reason_name(*why);
		}
		return {502, body};
	}
	emit(deps, "info", "local PR closed with requester authorization",
		Json{{"local_pr_id", local_pr_id}, {"session_id", opt_json(session_id)}, {"reason", opt_json(reason)},
			{"authorizer", Json{{"actor", requester.actor}}}});
	return {200, Json{{"closed", true}, {"local_pr_id", local_pr_id}}};
}

LocalPrMergeResult merge_local_pr_for_requester(const LocalPrMergeDeps& deps, const LocalPrMergeRequest& request) {
	LocalPrMergeResult out;
	const auto role = deps.role_of ? deps.role_of(request.platform, request.user_id) : std::nullopt;
	const auto authorization = staff::authorize_staff_capability(role, deps.input_authority, request.platform, request.user_id,
		staff::StaffCapability::merge_pr);
	if (!authorization.allowed) {
		out.reason = "not_authorized";
		out.detail = authorization.detail;
		return out;
	}
	try {
		deps.merge(request.local_pr_id);
	} catch (const std::exception& error) {
		if (deps.log_error) deps.log_error(error.what());
		out.reason = "merge_failed";
		out.detail = kLocalPrMergeFailureDetail;
		return out;
	}
	if (deps.audit) {
		deps.audit(Json{{"local_pr_id", request.local_pr_id}, {"session_id", request.session_id}, {"source", request.source},
			{"authorizer", Json{{"platform", std::string(staff::platform_name(request.platform))}, {"user_id", request.user_id},
							   {"role", authorization.role ? Json(std::string(staff::role_name(*authorization.role))) : Json(nullptr)}}}});
	}
	out.merged = true;
	out.role = authorization.role;
	return out;
}

} // namespace concordia::pr
