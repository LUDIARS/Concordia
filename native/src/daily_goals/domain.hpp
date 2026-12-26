// Domain: daily-goal-run
// デイリーゴールの言葉と値 (TS 版 src/daily-goal-run/{domain,labels}.ts。計画の決定 71、P9)。
// 状態・判定・種類は TS 版の表と口の文字列のまま持つ。JSON にすると TS 版の口と同じ鍵になる。
// Thread-safety: 値と純関数だけ
#pragma once
#include "staff/roles.hpp"

#include <lapilli/json.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::daily_goals {

using lapilli::json::Json;

//その日のうちに AI が実行してよい操作。投稿に人が書いた物だけ (CC-DG-INV-04)
enum Permission : std::size_t { kMerge, kTest, kService, kDeploy };
inline constexpr std::array<std::string_view, 4> kPermissionKeys = {"merge", "test", "service", "deploy"};
inline constexpr std::array<std::string_view, 4> kPermissionLabels = {"マージ", "テスト", "サービス操作", "反映"};
using Permissions = std::array<bool, 4>;

//登録した人と投稿の場所
struct Confirmer {
	std::string user_id;
	std::string guild_id;
	std::string channel_id;
	std::optional<std::string> message_id;
};

struct Goal {
	std::string id;
	std::string date;	//業務日 YYYY-MM-DD
	std::string project;
	std::string repo_path;
	std::string goal_text;
	std::vector<std::string> acceptance;
	std::vector<std::string> task_ids;
	Permissions permissions{};
	Confirmer confirmed_by;
	std::int64_t confirmed_at = 0;
	std::string status = "running";	//running・achieved・stopped・deadline。confirmed・exhausted・lost は旧方式の行だけ
	std::optional<std::string> session_id;	//旧方式だけ
	std::optional<std::string> stop_reason;
	std::optional<std::string> stopped_by;
	Json remaining;	//旧方式の「やり切り」の残り。無ければ null
	std::optional<std::string> source_message_id;
	Json progress;	//受入条件 → Cc が実在を確かめた証跡のキー。まだ照らしていなければ null
	std::optional<std::int64_t> alert_streak_since;
	std::int64_t alert_count = 0;
	std::int64_t created_at = 0;

	[[nodiscard]] bool active() const { return status == "confirmed" || status == "running"; }
	//受入条件に付いた証跡のキー
	[[nodiscard]] std::vector<std::string> refs_of(const std::string& item) const;
};

//投稿から読み取った物。quotes は項目 (project・goalText・acceptance.<n>・permissions.<key>) → 根拠にした本文
struct Extracted {
	std::optional<std::string> project;
	std::optional<std::string> goal_text;
	std::vector<std::string> acceptance;
	Permissions permissions{};
	std::vector<std::string> task_ids;
	Json quotes = Json::object();
};

//登録に要る 3 項目の名前 (project・goal・acceptance) と見出し
std::string_view field_label(std::string_view field);

struct Draft {
	std::string id;
	std::string business_date;
	std::string source_message_id;
	std::string author_user_id;
	std::string guild_id;
	std::string channel_id;
	std::optional<std::string> thread_id;
	std::vector<std::string> text_parts;	//元の投稿と、聞き返しのスレッドでの本人の返信
	std::optional<Extracted> extracted;
	std::vector<std::string> missing;
	std::string status = "open";	//open・registered・expired
	std::optional<std::string> goal_id;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
};

//業務日ごとの目標なし・9 時の知らせ・締切のまとめ
struct Day {
	std::string business_date;
	std::optional<std::string> no_goal_by;
	std::optional<std::int64_t> no_goal_at;
	std::string reminder_state = "none";	//none・queued・posted
	std::optional<std::string> reminder_message_id;
	std::optional<std::string> summary_title;
	std::optional<std::string> summary_markdown;
	std::string close_state = "none";	//none・stopping・summarized・journaled・posted・skipped
	std::string diary_state = "none";	//none・intent・unknown・written・unwritten・skipped
	std::string note_state = "none";
	std::optional<std::string> diary_url;
	std::optional<std::string> note_id;
	std::optional<std::string> note_url;
	std::optional<std::string> error;
	std::int64_t next_attempt_at = 0;
	std::int64_t updated_at = 0;
};

//操作した人。役職は社員名簿の物。無ければヒラ社員と同じ
struct Actor {
	std::string user_id;
	std::string guild_id;
	std::string channel_id;
	std::optional<std::string> message_id;
	bool is_bot = false;
	bool is_webhook = false;
	std::optional<staff::StaffRole> role;

	[[nodiscard]] bool human() const { return !is_bot && !is_webhook && !user_id.empty(); }
	[[nodiscard]] bool can(staff::StaffCapability capability) const { return staff::capability_allowed(role, capability); }
};

//Cc が集めた証跡
struct EvidenceItem {
	std::string key;	//commit:<sha>・pr:<origin>#12:merged・revisor:<id>:…・actio:<id>:done
	std::string kind;	//commit・pr・revisor・actio
	std::string summary;
	std::optional<std::int64_t> at;
};
struct Evidence {
	std::vector<EvidenceItem> items;
	Json task_statuses = Json::object();	//タスク ID → 状態
	std::vector<std::string> unavailable;	//読めなかった情報源

	[[nodiscard]] bool has(const std::string& key) const;
};

//判定。verdict は on_track・behind・stalled、outlook は reached・likely・at_risk・unlikely
struct AcceptanceJudgment {
	std::string item;
	std::string outlook;
	std::vector<std::string> refs;	//実在する証跡のキーだけ
};
struct Judgment {
	std::string verdict;
	std::string reason;
	std::vector<AcceptanceJudgment> acceptance;
};
bool is_verdict(std::string_view value);
bool is_outlook(std::string_view value);
std::string_view verdict_label(std::string_view verdict);
std::string_view outlook_label(std::string_view outlook);

struct Checkpoint {
	std::string id;
	std::string goal_id;
	std::int64_t at = 0;
	std::string kind;	//judgment・judge_failed・deadline。progress・completion・skipped_waiting は旧方式
	Evidence evidence;
	bool progress = false;
	std::optional<std::string> report;	//判定できなかった理由 (旧方式ではセッションの報告)
	std::string decision;	//go・reached・deadline
	std::optional<Judgment> judgment;
};

struct TimelineEntry {
	std::int64_t at = 0;
	std::string text;
};

//Discord の 1 通。kind は goal・reminder・summary
struct Card {
	std::string id;
	std::string kind;
	std::string ref_id;	//ゴールの ID か業務日
	std::int64_t revision = 1;
	std::int64_t delivered_revision = 0;
	std::optional<std::string> channel_id;
	std::optional<std::string> message_id;
	bool intent = false;
	std::string delivery_status = "pending";	//pending・delivered・unknown・failed
	std::optional<std::string> last_error;
};

struct Alert {
	std::string id;
	std::string goal_id;
	std::int64_t at = 0;
	std::string kind;	//first・repeat
	std::string verdict;
	std::string text;
	std::string mention_user_id;
	std::string status = "pending";	//pending・unknown・sent・failed
	std::optional<std::string> message_id;
	std::optional<std::string> last_error;
};

//人の操作を断る。code は forbidden・not_found・not_running・not_ready
class GoalConflict : public std::runtime_error {
public:
	GoalConflict(const std::string& message, std::string code) : std::runtime_error(message), code_(std::move(code)) {}
	[[nodiscard]] const std::string& code() const noexcept { return code_; }

private:
	std::string code_;
};

std::string describe_permissions(const Permissions& permissions);
std::string describe_tasks(const std::vector<std::string>& ids);

Json to_json(const Permissions& value);
Json to_json(const Confirmer& value);
Json to_json(const Goal& value);
Json to_json(const Extracted& value);
Json to_json(const Draft& value);
Json to_json(const Day& value);
Json to_json(const Evidence& value);
Json to_json(const Judgment& value);
Json to_json(const Checkpoint& value);
Json to_json(const TimelineEntry& value);
Json to_json(const Card& value);
Json to_json(const Alert& value);
template <class T>
Json list_json(const std::vector<T>& rows) {
	Json out = Json::array();
	for (const auto& row : rows) out.push_back(to_json(row));
	return out;
}

//表に置いた JSON から。形の違う所は空にする
Permissions permissions_from(const Json& value);
Confirmer confirmer_from(const Json& value);
Extracted extracted_from(const Json& value);
Evidence evidence_from(const Json& value);
Judgment judgment_from(const Json& value);
std::vector<std::string> strings_from(const Json& value);	//文字列でない物は落とす

//先に出た方を残して重なりを除く
std::vector<std::string> distinct(const std::vector<std::string>& values);

} // namespace concordia::daily_goals
