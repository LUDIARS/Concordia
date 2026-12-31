// Domain: taskflow
// Cc のタスク (concordia.taskflow.v3) を Actio で読み書きする口の芯 (TS 版 src/taskflow/actio-task-client.ts の写しのうち
// list・get (チームの後付け)・create・setStatus)。
//   - 読んだタスクは紐付けの範囲 (projectId・ownerId・チーム・source / pluginId) を必ず確かめ、外れていれば止める
//   - チームを決めない一覧には同じプロジェクトの他のチームのタスクも混ざるので、それだけは黙って除く
//   - サービスとしての紐付け (binding.hpp の authMode "service") は、持ち主でなくチームの一致で範囲を確かめ、一覧も見えるもの全部をチームで絞って読む
//   - 作成は (projectId, ownerId, teamId, 呼ぶ側の sourceRef) の sha256 を sourceRef にして、同じ作業を二重に作らない
//   - 同じタスクへの書き込みは 1 本ずつ (TS 版 serializeMetadata)
// P7c で棚卸し (listForTriage・cancelTriagedTask)・確認 (recordConfirmation)・一覧 (listForOverview) を足した。
// セッションの記録・PR の証拠・run の記録・計画 (critical path) の読み書きは、それを使う段で足す。
#pragma once
#include "actio/binding.hpp"
#include "actio/transport.hpp"
#include "taskflow/policy.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::actio {

inline constexpr const char* kWorkflowSource = "concordia.taskflow.v3";

//Actio のタスクの契約 (zod の Task)。形が違えば nullopt。知らない鍵は落とす
std::optional<lapilli::Json> parse_workflow_task(const lapilli::Json& value);
//Actio の status → Cc の status (open → pending、done / cancelled はそのまま、ほかは delegated)
std::string workflow_status(const std::string& remote);
//Cc の status → Actio の status
std::string remote_status(const std::string& status);

struct SessionMetadata {
	std::optional<std::string> issued_by_session_id;
	std::optional<std::string> working_session_id;
};
//TS 版 taskSessionMetadata。値が文字列でない・空白だけなら "Invalid Actio session metadata"
SessionMetadata task_session_metadata(const lapilli::Json& plugin_payload);

struct CreateInput {
	std::optional<std::string> issued_by_session_id;
	std::string source_ref;
	std::string title;
	std::string body;
	std::string kind;
	std::vector<std::string> memory_links;
	std::optional<std::string> status;	//既定 pending
	std::optional<std::string> due_at;
	std::optional<std::string> template_name;
	bool reuse_existing = false;
};

struct CreateResult {
	lapilli::Json task;
	bool existed = false;
};

//要求を 1 本送る口 (Transport::request。テストで差し替える)
using ActioRequest = std::function<lapilli::Json(const Binding&, const std::string& method, const std::string& path,
	const std::optional<lapilli::Json>& body)>;

//一覧 (overview) のページの読み取りの結果 (TS 版 ActioOverviewPages)。1 ページ以上読めた後の時間切れ・繋がらない・
//形の違う応答は、読めた分と理由 (partial_reason) を返す
struct OverviewPages {
	std::vector<lapilli::Json> tasks;
	std::optional<std::string> partial_reason;
};

//TS 版 overviewPageFailure
std::optional<std::string> overview_page_failure(int completed_pages, const std::string& code);

//Thread-safety: thread-safe (同じタスクの書き込みはタスクごとの鍵で 1 本ずつ。渡す request・warn も糸をまたいで呼べる物に限る)。再入: タスクの鍵の中で request を呼ぶので、request から同じタスクを書かない
class WorkflowClient {
public:
	explicit WorkflowClient(ActioRequest request, std::function<void(const std::string&)> warn = {});

	std::vector<lapilli::Json> list(const Binding& binding);
	lapilli::Json get(const Binding& binding, const std::string& id);
	CreateResult create(const Binding& binding, const CreateInput& input);
	//一覧 (TS 版 listForOverview)
	OverviewPages list_for_overview(const Binding& binding);
	//棚卸しの未着手 (TS 版 listForTriage)。古い記録も含む。チームの後付けはしない。各ページの前と最後に check を呼ぶ
	//(持ち時間を過ぎていれば check が投げる)。作業中のタスクは除く
	std::vector<taskflow::TriageTask> list_for_triage(const Binding& binding, const std::function<void()>& check);
	//承認された整理案の 1 件を cancelled にする (TS 版 cancelTriagedTask)。PATCH の応答が分からなくても読み戻して確かめる。
	//"cancelled" | "changed" | "unknown"
	std::string cancel_triaged_task(const Binding& binding, const taskflow::TriageCancellation& proposal, const std::string& marker);
	//確認チェックシートの 1 件を書く (TS 版 recordConfirmation)。"done" | "problem" | "changed" | "unknown"
	std::string record_confirmation(const Binding& binding, const taskflow::TriageTarget& target, const taskflow::ConfirmationDecision& decision,
		const std::function<bool()>& owns_work);
	lapilli::Json set_status(const Binding& binding, const std::string& id, const std::string& status);

	//(projectId, ownerId, teamId, sourceRef) の sha256 (作成の sourceRef)
	static std::string source_identity(const Binding& binding, const std::string& source_ref);

private:
	lapilli::Json decode(const Binding& binding, const lapilli::Json& response) const;
	lapilli::Json bind_team_late(const Binding& binding, const lapilli::Json& task);
	std::optional<taskflow::TriageTask> read_triaged_task(const Binding& binding, const std::string& id);
	std::shared_ptr<std::mutex> metadata_lock(const Binding& binding, const std::string& id);

	ActioRequest request_;
	std::function<void(const std::string&)> warn_;
	std::mutex locks_mutex_;
	std::map<std::string, std::weak_ptr<std::mutex>> locks_;
};

} // namespace concordia::actio
