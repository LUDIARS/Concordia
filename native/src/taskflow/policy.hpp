// Domain: taskflow
// Actio の朝の棚卸し (triage) と確認チェックシートの決まりごと。TS 版の次の写し:
//   src/taskflow/triage-policy.ts (分類 classifyTriageTasks・書き込み前の確かめ cancellationAction)
//   src/taskflow/triage-actio.ts (Actio のタスク → 棚卸しの 1 件。revision は内容の sha256)
//   src/taskflow/human-confirmation.ts・confirmation-policy.ts (確認の書き込みの中身と読み戻しの確かめ)
// 分類: 自動生成の未達記録 (unmet) / 人の確認待ち (review) / 重複 (duplicate) / 14 日超の放置 (stale) / 実作業 (work)。
// LLM は呼ばない (決まった規則だけ)。
#pragma once
#include "actio/binding.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace concordia::taskflow {

inline constexpr std::int64_t kStaleMs = 14LL * 24 * 60 * 60 * 1000;

enum class TriageCategory { unmet, review, duplicate, stale, work };
inline constexpr TriageCategory kTriageCategories[] = {TriageCategory::unmet, TriageCategory::review, TriageCategory::duplicate,
	TriageCategory::stale, TriageCategory::work};

const char* category_name(TriageCategory category);
std::optional<TriageCategory> parse_category(std::string_view name);
//TS 版 TRIAGE_LABEL
const char* category_label(TriageCategory category);

struct TriageTask {
	std::string id;
	std::string title;
	std::string body;
	std::string revision;
	std::optional<std::string> team;
	std::optional<std::string> source;
	std::string status;
	bool working = false;
	std::string created_at;
	std::string last_changed;
	std::vector<std::string> prs;
};

struct TriageTarget {
	std::string id;
	std::string title;
	std::string revision;
	bool operator==(const TriageTarget&) const = default;
};

TriageTarget target_of(const TriageTask& task);

struct TriageEntry {
	TriageTask task;
	TriageCategory category = TriageCategory::work;
	std::string reason;
	std::optional<TriageTask> keep;
};

struct TriageCancellation {
	TriageTarget task;
	std::optional<TriageTarget> keep;
	std::string reason;
};

//TS 版 classifyTriageTasks (CC-TF-TRIAGE-01)。古い順 (createdAt、同じなら id) に並べ、同じ写しは最も古いものを残す
std::vector<TriageEntry> classify_triage_tasks(const std::vector<TriageTask>& tasks, std::int64_t now_ms);

//TS 版 cancellationAction (CC-TF-TRIAGE-02)。true なら cancel、false なら changed
bool may_cancel(const TriageCancellation& proposal, const std::optional<TriageTask>& target, const std::optional<TriageTask>& kept);

//TS 版 isTriageTaskInScope (projectId・ownerId・チーム)
bool is_triage_task_in_scope(const actio::Binding& binding, const lapilli::Json& task);
//TS 版 triageTask。task は parse_workflow_task を通した形。description が無ければ ActioError
//("Actio triage task description missing")、セッションの値が壊れていれば ActioError
TriageTask triage_task(const lapilli::Json& task);

//TS 版 isHumanConfirmation
bool is_human_confirmation(std::string_view title);

enum class ConfirmationAction { confirmed, problem };
const char* confirmation_action_name(ConfirmationAction action);

struct ConfirmationDecision {
	std::string id;
	ConfirmationAction action = ConfirmationAction::confirmed;
	std::string note;	//confirmed は空
	std::string actor;
	std::int64_t at = 0;
};

struct ConfirmationPatch {
	std::string status;	//"done" | "open"
	std::string description;
};

//TS 版 confirmationPatch。書いてはいけない (内容が変わった・作業中など) なら nullopt
std::optional<ConfirmationPatch> confirmation_patch(const std::optional<TriageTask>& task, const TriageTarget& target,
	const ConfirmationDecision& decision);
//TS 版 confirmationReadback
bool confirmation_readback(const std::optional<TriageTask>& task, const ConfirmationPatch& patch);

//TS 版の書き込みの結果の名前 ("done" | "problem" | "changed" | "unknown")
using ConfirmationOutcome = std::string;
//TS 版 TriageWriteResult ("cancelled" | "changed" | "unknown")
using TriageWriteResult = std::string;

} // namespace concordia::taskflow
