// Domain: workflow-loops
// @spec ワークフローのループの見える化 / 4. 読み手
#include "loops/readers.hpp"

#include "auto_loop/business_day.hpp"
#include "auto_loop/report.hpp"
#include "auto_loop/store.hpp"
#include "daily_goals/day.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>

#include <algorithm>
#include <map>

namespace concordia::loops {

using org::Json;

namespace {

std::string text(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }
std::int64_t number(const Json& row, const char* column) { return row.at(column).is_null() ? 0 : row.at(column).get<std::int64_t>(); }
std::string count_text(std::int64_t value) { return std::to_string(value) + " 件"; }

//1 つの拠点の、今日の作業と持っている作業
struct SiteWork {
	std::vector<Json> open;
	std::vector<Json> finished_today;
};
SiteWork site_work(org::Tx& tx, const std::string& site_id, std::int64_t now_ms) {
	SiteWork out;
	const auto today = auto_loop::business_date(now_ms);
	for (auto& row : tx.query("SELECT state, project, claimed_at, updated_at FROM nexus_loop_claims WHERE site_id=? ORDER BY claimed_at", {site_id}, {"claimed_at", "updated_at"})) {
		const auto state = text(row, "state");
		if (state == "held" || state == "unknown") out.open.push_back(std::move(row));
		else if (auto_loop::business_date(number(row, "updated_at")) == today) out.finished_today.push_back(std::move(row));
	}
	std::ranges::stable_sort(out.finished_today, {}, [](const Json& row) { return row.at("updated_at").get<std::int64_t>(); });
	return out;
}

std::string backlog(const auto_loop::LoopReport& report) {
	return "待ちは " + count_text(report.totals.waiting) + "、枠は " + std::to_string(report.slots_used) + " / " + std::to_string(report.slots_limit) + " です。";
}

//作業を持っていないときの段と、だれの番か
void describe_idle(Item& item, const auto_loop::LoopReport& report) {
	item.code = "waiting";
	if (!report.running) {
		item.condition = Condition::resting;
		item.who = "拠点の持ち主";
		item.what = report.switched_on ? "ループは止まっています。" + backlog(report) : "スイッチが切れています。";
	} else if (report.totals.human_reply > 0) {
		item.code = "humanReply";
		item.condition = Condition::human;
		item.who = "拠点の持ち主";
		item.what = "人の権限が要る作業 " + count_text(report.totals.human_reply) + "が、返事を待っています。" + backlog(report);
	} else if (report.totals.waiting > 0) {
		item.who = "Nexus";
		item.what = "次の作業を選んで、点検しています。" + backlog(report);
	} else {
		item.condition = Condition::resting;
		item.who = "新しい作業";
		item.what = "待っている作業がありません。";
	}
}

void describe_work(Item& item, const SiteWork& work, const auto_loop::LoopReport& report) {
	const bool lost = std::ranges::any_of(work.open, [](const Json& row) { return text(row, "state") == "unknown"; });
	item.code = lost ? "unknown" : "held";
	item.project = work.open.size() == 1 ? text(work.open.front(), "project") : "";
	item.since = number(work.open.front(), lost ? "updated_at" : "claimed_at");
	if (lost) {
		item.condition = Condition::human;
		item.who = "管理者";
		item.what = "結果の分からない作業があります。終わったかを確かめて、人が空けるまで、ほかの Nexus には渡しません。";
	} else {
		item.who = "Nexus";
		item.what = "作業を " + count_text(static_cast<std::int64_t>(work.open.size())) + "持って進めています。" + backlog(report);
	}
}

Item loop_item(org::Tx& tx, const Json& row, const std::function<std::string(const std::string&)>& site_name, std::int64_t now_ms) {
	const auto site_id = text(row, "site_id");
	Item item;
	item.key = site_key(site_id);
	item.site = site_id;
	item.label = site_name ? site_name(site_id) : site_id;
	const auto work = site_work(tx, site_id, now_ms);
	const auto report = auto_loop::parse_loop_report(text(row, "body"));
	if (!report.value) {
		//前の版が残した、今は読めない形の状況
		item.code = "waiting";
		item.condition = Condition::unknown;
		item.who = "分かりません";
		item.what = "この拠点の状況を読めません。次の報告で置き換わります。";
		return item;
	}
	work.open.empty() ? describe_idle(item, *report.value) : describe_work(item, work, *report.value);
	item.lap = static_cast<std::int64_t>(work.finished_today.size() + (work.open.empty() ? 0 : 1));
	std::int64_t turn = 0;
	for (const auto& done : work.finished_today) item.past.push_back({++turn, number(done, "claimed_at"), number(done, "updated_at")});
	const auto received = number(row, "received_at");
	if (now_ms - received > auto_loop::kSilentAfterMs) {
		item.condition = Condition::unknown;
		item.who = "分かりません";
		item.what = "この拠点からの報告が 15 分より長く途絶えています。見えているのは、最後の報告の内容です。";
		item.since = received;
	}
	return item;
}

std::string sprint_wait(const std::string& phase) {
	if (phase == "implementation") return "タスクが進み、確認へ出されるのを待っています。";
	if (phase == "acceptance") return "受入確認の「承認・確定」か「差し戻す」を待っています。";
	if (phase == "retrospective") return "振り返りの「承認・確定」を待っています。";
	if (phase == "next_planning") return "次のスプリントの計画の「承認・確定」を待っています。";
	return "計画の「承認・確定」を待っています。";
}

Item sprint_item(const Json& projection, std::int64_t lap) {
	Item item;
	item.family = "actio:" + projection.at("teamId").get<std::string>() + ":";
	item.key = projection.at("dialogueKey").get<std::string>();
	item.label = projection.at("sprintName").get<std::string>();
	item.lap = lap;
	const auto phase = projection.at("phase").get<std::string>();
	item.code = phase;
	if (projection.at("held") == true) {
		item.condition = Condition::resting;
		item.who = "承認する人";
		item.what = "「保留する」が選ばれています。「再開する」まで動きません。";
	} else {
		item.condition = phase == "implementation" ? Condition::moving : Condition::human;
		item.who = phase == "implementation" ? "作業する側" : "承認する人";
		item.what = sprint_wait(phase);
	}
	return item;
}

Item draft_item(const Json& row) {
	Item item;
	item.key = text(row, "id");
	item.label = text(row, "business_date") + " の投稿";
	item.code = "draft";
	item.condition = Condition::human;
	item.who = "投稿した人";
	item.what = "登録に足りない項目を聞き返して、返事を待っています。";
	item.since = number(row, "updated_at");
	return item;
}

Item goal_item(org::Tx& tx, const Json& row, const std::string& boundary, std::int64_t checkpoint_minutes, std::int64_t now_ms) {
	constexpr std::int64_t kMinuteMs = 60'000;
	Item item;
	item.key = text(row, "id");
	item.project = text(row, "project");
	item.label = item.project + " " + text(row, "date");
	item.code = "running";
	const auto checked = tx.first("SELECT COUNT(*) AS checks, MAX(at) AS last_at FROM daily_goal_checkpoints WHERE goal_id=?", {item.key}, {"checks", "last_at"});
	item.lap = checked ? number(*checked, "checks") : 0;
	const auto last = checked && *item.lap > 0 ? number(*checked, "last_at") : number(row, "confirmed_at");
	item.since = last;	//最後の確認から
	//確認の間隔の 2 倍を過ぎても次が無ければ、見守りが動いていない
	item.due_at = last + 2 * checkpoint_minutes * kMinuteMs;
	const bool past_deadline = daily_goals::is_past_deadline(text(row, "date"), now_ms, boundary);
	item.condition = now_ms > *item.due_at || past_deadline ? Condition::late : Condition::moving;
	item.who = "Cc の AI";
	item.what = past_deadline ? "締切を過ぎましたが、まだ閉じていません。" : std::to_string(checkpoint_minutes) + " 分ごとの確認で見守っています。締切は " + daily_goals::describe_deadline(text(row, "date"), boundary) + " です。";
	return item;
}

//まとめと記載が残っている日
Item day_item(const Json& row) {
	Item item;
	const auto date = text(row, "business_date");
	item.key = "day:" + date;
	item.label = date + " のまとめ";
	item.code = text(row, "close_state");
	item.since = number(row, "updated_at");
	const bool failing = !row.at("error").is_null();
	item.condition = failing ? Condition::late : Condition::moving;
	item.who = "Cc";
	item.what = item.code == "stopping" ? "その日のまとめを作っています。" : failing ? "Memoria へ書けていません。間を空けて、もう一度書きます。" : "まとめを Memoria へ書いています。";
	return item;
}

} // namespace

std::string site_key(const std::string& site_id) { return "site-" + lapilli::crypto::sha256_hex(site_id).substr(0, 16); }

std::optional<Items> read_auto_loop(org::Tx& tx, const std::function<std::string(const std::string&)>& site_name, std::int64_t now_ms) {
	if (!tx.has_table("nexus_loop_sites") || !tx.has_table("nexus_loop_claims")) return std::nullopt;
	Items out;
	for (const auto& row : tx.query("SELECT site_id, body, received_at FROM nexus_loop_sites ORDER BY site_id", {}, {"received_at"})) out.push_back(loop_item(tx, row, site_name, now_ms));
	return out;
}

std::optional<Items> read_sprints(org::Tx& tx) {
	if (!tx.has_table("sprint_dialogues")) return std::nullopt;
	Items out;
	std::map<std::string, std::int64_t> laps;	//チーム → 何本め
	for (const auto& row : tx.query("SELECT projection FROM sprint_dialogues ORDER BY rowid")) {
		const auto projection = lapilli::json::parse(text(row, "projection"));
		auto item = sprint_item(projection, ++laps[projection.at("teamId").get<std::string>()]);
		if (projection.at("closed") == true) {
			item.code = "closed";
			item.ended = true;
		}
		out.push_back(std::move(item));
	}
	return out;
}

std::optional<Items> read_daily_goals(org::Tx& tx, const std::string& boundary, std::int64_t checkpoint_minutes, std::int64_t now_ms) {
	if (!tx.has_table("daily_goals") || !tx.has_table("daily_goal_checkpoints")) return std::nullopt;
	Items out;
	if (tx.has_table("daily_goal_drafts")) {
		for (const auto& row : tx.query("SELECT id, business_date, updated_at FROM daily_goal_drafts WHERE status='open' ORDER BY rowid", {}, {"updated_at"})) out.push_back(draft_item(row));
	}
	for (const auto& row : tx.query("SELECT id, project, date, confirmed_at FROM daily_goals WHERE status IN ('confirmed','running') ORDER BY confirmed_at", {}, {"confirmed_at"})) {
		out.push_back(goal_item(tx, row, boundary, checkpoint_minutes, now_ms));
	}
	if (tx.has_table("daily_goal_days")) {
		for (const auto& row : tx.query("SELECT business_date, close_state, error, updated_at FROM daily_goal_days WHERE close_state='stopping' OR (close_state IN ('summarized','journaled','posted') "
										"AND (diary_state NOT IN ('written','skipped') OR note_state NOT IN ('written','skipped'))) ORDER BY business_date", {}, {"updated_at"})) out.push_back(day_item(row));
	}
	return out;
}

} // namespace concordia::loops
