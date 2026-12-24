// Domain: taskflow
// 棚卸しの日次の予約・人の判断・確認チェックシートの保存 (TS 版 src/taskflow/triage-repository.ts・
// confirmation-repository.ts の写し)。表は TS 版の移行 181 (actio_triage_*) と 184 (actio_checksheet_*) と同じ形:
// 無ければ作り、あれば要る列があるかを確かめる (足りなければ TriageSchemaError で起動を止める)。
// Actio の状態はここに持たない (書き込みの予約と人の判断だけ)。
// TS 版との違い: 整理案の質問は Discord の質問カード (discord_pending_questions) ではなく管制カード (出所 actio-triage) にした
// (計画の決定 39)。question_id の列は TS 版の行のために残し、C++ 版は書かない。カードを取る・判断するは整理案の ID で行う。
// 接続 1 本を mutex で守る (定期の糸と HTTP の糸から呼ぶ)。
#pragma once
#include "taskflow/report.hpp"
#include "taskflow/scan.hpp"

#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::taskflow {

inline constexpr std::int64_t kConfirmationPageSize = 25;

class TriageSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//表を用意する (無ければ作る。あれば列を確かめる)
void ensure_triage_schema(lapilli::sqlite::Database& db);

struct DayRow {
	std::string date;
	std::int64_t started = 0;
	std::optional<std::string> report;	//JSON の文字列 (保存の前は null)
	std::string delivery;	//"pending" | "sending" | "sent"
};

struct StoredProposal {
	TriageProposal plan;
	std::string decision;	//"pending" | "held" | "approved" | "applying" | "finished"
	std::optional<std::string> actor;
	bool card_claimed = false;
	bool result_claimed = false;
	lapilli::Json results = lapilli::Json::object();	//task id → "cancelled" | "changed" | "unknown"
};

struct ChecksheetDay {
	std::string date;
	bool discovery_failed = false;
	bool ready = false;
};

struct ChecksheetProject {
	std::int64_t id = 0;
	std::string name;
	std::optional<std::string> error;
	std::int64_t total = 0;
	std::int64_t unknown = 0;
	std::int64_t queued = 0;
};

struct ChecksheetItem {
	std::string task_id;
	std::string title;
	std::string revision;
	lapilli::Json prs = lapilli::Json::array();
	std::optional<std::string> outcome;
	std::optional<std::string> decision_id;
	std::optional<std::string> action;
	std::optional<std::string> note;
	std::optional<std::string> actor;
	std::optional<std::int64_t> at;
};

struct ConfirmationSelection {
	std::string task_id;
	std::string revision;
	ConfirmationAction action = ConfirmationAction::confirmed;
	std::string note;
};

struct ConfirmationJob {
	std::string id;
	ConfirmationAction action = ConfirmationAction::confirmed;
	std::string note;
	std::string actor;
	std::int64_t at = 0;
	std::string task_id;
	std::string title;
	std::string revision;
	std::string binding_key;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class TriageRepository {
public:
	//ensure_triage_schema を済ませた接続を渡す
	explicit TriageRepository(lapilli::sqlite::Database db);

	//その日の棚卸しを 1 回だけ取る
	bool reserve(const std::string& date, std::int64_t now_ms);
	//1 回のトランザクションで整理案・チェックシート・記録を置く
	void save(const TriageReport& report, const std::vector<TriageProposal>& plans, const std::vector<ConfirmationProject>& confirmations);
	std::optional<ChecksheetDay> checksheet_day(const std::optional<std::string>& date);
	std::optional<DayRow> day(const std::optional<std::string>& date);
	std::vector<StoredProposal> proposals(const std::string& date);
	std::vector<StoredProposal> approved();
	//判断を待っている整理案 (日を問わない。古い順)
	std::vector<StoredProposal> pending();
	std::optional<StoredProposal> proposal(const std::string& id);
	bool claim_application(const std::string& id);
	bool claim_write(const std::string& binding_key, const TriageTarget& target);
	void release_unchanged_write(const std::string& binding_key, const TriageTarget& target);
	void record_results(const std::string& id, const lapilli::Json& results, bool done);
	bool claim_delivery(const std::string& date);
	void sent(const std::string& date);
	//判断を待つ整理案のカードを 1 回だけ取る
	bool claim_card(const std::string& id);
	bool claim_result_notice(const std::string& id);
	//判断を待つ整理案に判断 ("approved" | "held") を書く。書けたら true
	bool decide(const std::string& id, const std::string& actor, const std::string& decision);

	//確認チェックシート (TS 版 ConfirmationRepository)
	std::optional<bool> checksheet_discovery_failed(const std::string& day);
	std::vector<ChecksheetProject> checksheet_projects(const std::string& day, const std::set<std::string>& active);
	//その日のプロジェクトでなければ nullopt
	std::optional<std::vector<ChecksheetItem>> checksheet_page(const std::string& day, std::int64_t project, std::int64_t page,
		const std::set<std::string>& active);
	std::int64_t submit(const std::string& day, std::int64_t project, const std::vector<ConfirmationSelection>& selections,
		const std::string& actor, std::int64_t at, const std::function<std::string()>& new_id);
	std::vector<ConfirmationJob> queued();
	bool claim(const std::string& id);
	void finish(const std::string& id, const std::string& outcome);

private:
	std::vector<StoredProposal> query_proposals(std::string_view sql, const std::optional<std::string>& arg);

	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

} // namespace concordia::taskflow
