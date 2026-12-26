// Domain: bug-bounty
// バグ報告・報告者・企画の台帳 (TS 版 src/db/bounty-{reports,reporters,events}-repo.ts の写し。計画の決定 64、P9)。
// 表は TS 版と同じ形。行は表の列の順の JSON で返す。状態の遷移は「今の状態のときだけ書き換える」で、判断の後に別の書き込みが入っても上書きしない。
// Thread-safety: thread-safe (org::Store)
#pragma once
#include "bounty/domain.hpp"

namespace concordia::bounty {

//表が無ければ作る。あるのに列が足りなければ std::runtime_error
void ensure_schema(lapilli::sqlite::Database& db);

//履歴の 1 件。from・to は遷移のときは状態
struct HistoryEntry {
	std::string kind;	//received・amended・withdrawn・triage_result・verdict_changed・appeal・task_created・hotfix_started・pr_recorded・deployed・notified
	std::string actor_kind;	//ai・human・system
	std::optional<std::string> actor_id{};
	std::optional<std::string> from{};
	std::optional<std::string> to{};
};

struct ListFilter {
	std::optional<std::string> status;
	std::optional<std::string> project;
	std::optional<std::string> company;	//"" は本社
	std::optional<std::string> event;	//"" は企画なし
};

struct Page {
	std::vector<Json> rows;
	std::int64_t total = 0;
};

//企画 (TS 版 BountyEventRecord)
struct EventFields {
	std::string title;
	std::int64_t starts_at = 0;
	std::int64_t ends_at = 0;
	std::vector<std::string> projects;
	std::vector<std::string> channels;
	std::string guidance;
};
struct Event {
	std::string id;
	EventFields fields;
	std::optional<std::int64_t> ended_early_at;
	std::optional<std::string> ended_by;
	std::string created_by;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
};

class Store {
public:
	Store(lapilli::sqlite::Database db, org::Clock clock) : store_(std::move(db)), clock_(std::move(clock)) {}
	[[nodiscard]] std::int64_t now() const { return clock_.now_ms(); }
	[[nodiscard]] std::string new_uuid() const { return clock_.new_uuid(); }

	//---- 報告
	struct Created {
		Json row;
		bool created = false;	//false は同じ冪等キーの報告が既にあった
	};
	//input は受付の欄 (列の名前)
	Created create_report(const Json& input, const std::string& actor_kind, const std::optional<std::string>& actor_id, std::int64_t now);
	std::optional<Json> report(const std::string& id);
	std::optional<Json> report_by_key(const std::string& intake_key);
	//from のときだけ to へ。patch は列の JSON (真偽は 0 / 1)。先を越されたら false
	bool move(const Json& report, const std::string& to, const Json& patch, const HistoryEntry& entry, std::int64_t now);
	//状態を変えずに書く。expected があれば、その状態のときだけ
	bool update(const std::string& id, const std::optional<std::string>& expected, const Json& patch, const std::optional<HistoryEntry>& entry, std::int64_t now);
	void record(const std::string& id, const HistoryEntry& entry, std::int64_t now);
	std::vector<Json> history(const std::string& id);

	Page list(const ListFilter& filter, std::int64_t limit, std::int64_t offset);
	std::vector<Json> with_status(const std::vector<std::string>& statuses, std::int64_t limit);
	//同じプロジェクトの未解決の報告 (重複の判定の材料)
	std::vector<Json> open_for_project(const std::string& project, const std::string& exclude_id, std::int64_t limit);
	std::int64_t hotfixes_since(const std::string& project, std::int64_t since);
	std::vector<Json> awaiting_deploy(const std::string& project, const std::vector<std::string>& pull_requests);
	std::vector<Json> accepted_for_project(const std::string& project, std::int64_t limit);

	//---- 報告者
	std::optional<Json> reporter(const std::string& id);
	std::optional<Json> reporter_by_key(const PersonKey& key);
	Json ensure_reporter(const PersonKey& key, std::int64_t now);
	Json set_public_name(const PersonKey& key, const std::optional<std::string>& name, std::int64_t now);
	//報告に添える公開名の持ち主 (人は本人、セッションは依頼者)
	std::optional<std::string> public_name_for(const Json& report);

	//---- 企画
	Event create_event(const EventFields& fields, const std::string& created_by, std::int64_t now);
	std::optional<Event> event(const std::string& id);
	std::vector<Event> events();
	std::vector<Event> open_events(std::int64_t now);	//早く終わる順
	bool update_event(const Event& current, const EventFields& fields, std::int64_t now);
	bool end_event(const std::string& id, const std::string& ended_by, std::int64_t now);

private:
	org::Store store_;
	org::Clock clock_;
};

} // namespace concordia::bounty
