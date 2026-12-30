// Domain: taskflow
// 棚卸しの 1 日分の読み取り (TS 版 src/taskflow/triage-scan.ts の写し)。
//   - 紐付け (本社のものだけ。子会社は呼ぶ側が除く) ごとに Actio の未着手を読んで分類する
//   - 紐付けは 4 つずつ並べて読み、1 つの紐付けの持ち時間は 90 秒 (超えたら時間切れとして記録して次へ)
//   - 未達記録と重複は「閉じる整理案」(人の判断を待つ) に、人の確認待ちは確認チェックシートに載せる
// TS 版との違い: TS 版は 90 秒で読みかけの要求を捨てて先へ進む。C++ 版はページの間で持ち時間を確かめ、読み終えた後にも
// 確かめる (要求 1 本は Actio の口の持ち時間 10 秒で切れる)。
#pragma once
#include "actio/binding.hpp"
#include "taskflow/policy.hpp"
#include "taskflow/report.hpp"

#include <lapilli/json.hpp>

#include <chrono>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::taskflow {

inline constexpr std::chrono::milliseconds kProjectBudget{90'000};
inline constexpr std::size_t kProjectConcurrency = 4;

//持ち時間を過ぎた (TS 版 TriageTimeout)
class TriageTimeout : public std::runtime_error {
public:
	TriageTimeout() : std::runtime_error("triage budget exceeded") {}
};

//持ち時間の確かめ。過ぎていれば TriageTimeout を投げる
using BudgetCheck = std::function<void()>;

//TS 版 triageBindingKey: JSON.stringify([projectId, ownerId, teamId, subsidiaryId])
std::string triage_binding_key(const actio::Binding& binding);

struct TriageProposal {
	std::string id;
	std::string date;
	std::string project;
	std::string binding_key;
	std::string label;
	std::vector<TriageCancellation> items;
};

lapilli::Json proposal_json(const TriageProposal& proposal);
//形が違えば std::invalid_argument
TriageProposal parse_proposal(const lapilli::Json& value);

struct ConfirmationItem {
	std::string id;
	std::string title;
	std::string revision;
	std::vector<std::string> prs;
};

struct ConfirmationProject {
	std::string name;
	std::string binding_key;
	std::optional<std::string> error;
	std::vector<ConfirmationItem> items;
};

struct ScanResult {
	TriageReport report;
	std::vector<TriageProposal> proposals;
	std::vector<ConfirmationProject> confirmations;
};

struct ScanInput {
	std::string date;
	std::int64_t now_ms = 0;
	std::function<std::vector<actio::Binding>()> bindings;
	std::function<std::vector<TriageTask>(const actio::Binding&, const BudgetCheck&)> list;
	std::function<std::string()> new_id;	//整理案の ID (TS 版 randomUUID)
	std::chrono::milliseconds budget = kProjectBudget;
};

//TS 版 scanTriage
ScanResult scan_triage(const ScanInput& input);

} // namespace concordia::taskflow
