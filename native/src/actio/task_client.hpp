// Cc のタスク (concordia.taskflow.v3) を Actio で読み書きする口の芯 (TS 版 src/taskflow/actio-task-client.ts の写しのうち
// list・get (チームの後付け)・create・setStatus)。
//   - 読んだタスクは紐付けの範囲 (projectId・ownerId・チーム・source / pluginId) を必ず確かめ、外れていれば止める
//   - チームを決めない一覧には同じプロジェクトの他のチームのタスクも混ざるので、それだけは黙って除く
//   - 作成は (projectId, ownerId, teamId, 呼ぶ側の sourceRef) の sha256 を sourceRef にして、同じ作業を二重に作らない
//   - 同じタスクへの書き込みは 1 本ずつ (TS 版 serializeMetadata)
// セッションの記録・PR の証拠・run の記録・振り分け (triage)・確認・計画 (critical path) の読み書きは、それを使う段
// (P7c ほか) で足す。
#pragma once
#include "actio/binding.hpp"
#include "actio/transport.hpp"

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

class WorkflowClient {
public:
	explicit WorkflowClient(ActioRequest request, std::function<void(const std::string&)> warn = {});

	std::vector<lapilli::Json> list(const Binding& binding);
	lapilli::Json get(const Binding& binding, const std::string& id);
	CreateResult create(const Binding& binding, const CreateInput& input);
	lapilli::Json set_status(const Binding& binding, const std::string& id, const std::string& status);

	//(projectId, ownerId, teamId, sourceRef) の sha256 (作成の sourceRef)
	static std::string source_identity(const Binding& binding, const std::string& source_ref);

private:
	lapilli::Json decode(const Binding& binding, const lapilli::Json& response) const;
	lapilli::Json bind_team_late(const Binding& binding, const lapilli::Json& task);
	std::shared_ptr<std::mutex> metadata_lock(const Binding& binding, const std::string& id);

	ActioRequest request_;
	std::function<void(const std::string&)> warn_;
	std::mutex locks_mutex_;
	std::map<std::string, std::weak_ptr<std::mutex>> locks_;
};

} // namespace concordia::actio
