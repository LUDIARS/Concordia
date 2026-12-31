// Domain: taskflow
#include "actio/failure.hpp"

#include <map>
#include <vector>

namespace concordia::actio {

namespace {

const std::map<std::string, FailureDescription>& known() {
	static const std::map<std::string, FailureDescription> table = [] {
		std::map<std::string, FailureDescription> t;
		const auto put = [&t](const std::vector<std::string>& messages, const FailureDescription& d) {
			for (const auto& m : messages) t.emplace(m, d);
		};
		put({"CONCORDIA_ACTIO_TASK_BINDINGS is required and must be JSON", "Invalid CONCORDIA_ACTIO_TASK_BINDINGS",
				"Actio binding repoPath must be absolute", "Subsidiary Actio binding requires teamId",
				"Duplicate Actio project ownership binding", "Invalid Actio authentication binding", "Actio task credential is required"},
			{"actio_configuration_invalid", 503, "Actio の接続設定・認証設定を確認してください。"});
		put({kServiceReadOnly},
			{"actio_read_only", 403, "公開モードの Actio のタスクは読み取りだけです。Actio の画面で変更してください。"});
		put({kServiceLinkRequired}, {"actio_configuration_invalid", 503,
			"サービスとして Actio を読むには CONCORDIA_SERVICE_LINK=1 と CONCORDIA_SERVICE_LINK_ACTIO=1 が要ります。"});
		put({"Actio task project binding missing or ambiguous"},
			{"actio_binding_invalid", 503, "作業リポジトリのプロジェクトコードと Actio の登録・組織範囲を確認してください。"});
		put({"Actio project registration is ambiguous"}, {"actio_project_ambiguous", 503, "Actio のプロジェクト登録を一意に特定できません。"});
		put({"Actio project team registration is ambiguous"},
			{"actio_project_ambiguous", 503, "Actio のプロジェクトに複数チームが登録されています。actio_team_id で対象チームを指定してください。"});
		put({"Actio team is not registered for the project"},
			{"actio_team_invalid", 400, "指定したチームはこのプロジェクトの Actio 登録チームに含まれていません。候補チームから選んでください。"});
		put({"Invalid Actio project list response"}, {"actio_response_invalid", 502, "Actio のプロジェクト一覧が契約と一致しません。"});
		put({"Task repository identity could not be resolved"},
			{"task_repository_unresolved", 503, "作業リポジトリを特定できません。Git の登録を確認してください。"});
		put({kServiceUnavailable}, {"actio_unavailable", 503, "Actio の稼働状態を確認してください。"});
		put({kReadTimedOut}, {"actio_read_timeout", 503, "Actio の読み取りが時間切れになりました。再取得できます。"});
		put({"Actio read connection failed"}, {"actio_unreachable", 503, "Actio に接続できませんでした。接続が回復したら再取得してください。"});
		put({kLookupFailed}, {"actio_service_lookup_failed", 503,
			"Excubitor から Actio の接続先を取得できませんでした (Actio の停止とは別)。Excubitor の応答を確認して再試行してください。"});
		put({"Actio task identity mismatch", "Actio task authentication mode mismatch", "Actio task ownership mismatch",
				"Actio task team access mismatch", "Actio dependency ownership mismatch"},
			{"actio_scope_denied", 403, "Actio の所有者・組織・認証方式が対象と一致しません。"});
		put({"Invalid Actio task list response", "Invalid Actio task response", "Actio source identity mismatch",
				"Invalid Actio team list response", "Invalid Actio read response", "Actio task list cursor repeated",
				"Actio task list exceeded the page limit"},
			{"actio_response_invalid", 502, "Actio の応答がタスクの契約と一致しません。"});
		put({"Actio task request identity reused with different content"},
			{"task_identity_conflict", 409, "同じ依頼 ID に異なる内容が指定されています。元の依頼を確認してください。"});
		put({"Actio task already associated with a delegation; inspect that run before retry"},
			{"task_execution_conflict", 409, "タスクは既存の実行に関連付いています。その実行を確認してください。"});
		put({"Legacy task file references require explicit Actio migration"},
			{"task_migration_required", 409, "旧タスク参照には明示的な Actio 移行が必要です。"});
		put({"Actio task reference required"}, {"task_reference_invalid", 400, "Actio タスク参照を指定してください。"});
		put({kOutcomeUnknown}, {"actio_outcome_unknown", 503, "Actio の処理結果が不明です。同じ依頼 ID で結果を照合してください。"});
		return t;
	}();
	return table;
}

//^Actio task request rejected \(\d{3}\)$
bool is_rejected(const std::string& message) {
	static const std::string prefix = "Actio task request rejected (";
	if (message.size() != prefix.size() + 4 || message.compare(0, prefix.size(), prefix) != 0 || message.back() != ')') return false;
	for (std::size_t i = prefix.size(); i < prefix.size() + 3; ++i) {
		if (message[i] < '0' || message[i] > '9') return false;
	}
	return true;
}

} // namespace

FailureDescription describe_failure(const std::string& message) {
	if (message == "Task working session changed") {
		return {"task_worker_conflict", 409, "タスクの担当が変わりました。現在の担当を確認してください。"};
	}
	if (message == "Invalid Actio session metadata") {
		return {"actio_response_invalid", 502, "タスクのセッション情報が契約と一致しません。"};
	}
	if (const auto it = known().find(message); it != known().end()) return it->second;
	if (is_rejected(message)) {
		return {"actio_request_rejected", 502, "Actio が要求を拒否しました。接続先の API 契約と権限を確認してください。"};
	}
	return {"taskflow_internal_error", 500, "タスクワークフロー内部でエラーが発生しました。診断ログを確認してください。"};
}

std::string classify_request_failure(const std::string& method, bool timed_out, bool invalid_json) {
	if (method != "GET") return kOutcomeUnknown;
	if (timed_out) return kReadTimedOut;
	if (invalid_json) return "Invalid Actio read response";
	return "Actio read connection failed";
}

std::optional<int> read_retry_delay(const std::string& method, const std::string& reason, int attempt, double remaining_ms,
	std::optional<int> status) {
	constexpr int delay_ms = 150;
	if (method != "GET" || attempt != 1 || remaining_ms <= delay_ms) return std::nullopt;
	if (reason == "actio_unreachable" || reason == "actio_read_timeout") return delay_ms;
	if (reason == "actio_request_rejected" && status && (*status == 502 || *status == 503 || *status == 504)) return delay_ms;
	return std::nullopt;
}

std::string rejected_message(int status) {
	return "Actio task request rejected (" + std::to_string(status) + ")";
}

} // namespace concordia::actio
