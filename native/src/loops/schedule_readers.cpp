// Domain: workflow-loops
// @spec ワークフローのループの見える化 / 4. 読み手
#include "loops/readers.hpp"

#include "cron/jobs.hpp"
#include "cron/policy.hpp"
#include "cron/schedule.hpp"
#include "shared/iso_time.hpp"

#include <algorithm>
#include <map>

namespace concordia::loops {

using org::Json;

namespace {

constexpr std::int64_t kMinuteMs = 60'000;
constexpr std::int64_t kReadingLimitMs = 10 * kMinuteMs;	//棚卸しの読み取りは、1 つの紐付けに 90 秒まで

std::string text(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }
std::int64_t number(const Json& row, const char* column) { return row.at(column).is_null() ? 0 : row.at(column).get<std::int64_t>(); }
std::optional<std::int64_t> time_of(const Json& row, const char* column) {
	const auto value = org::text_of(row, column);
	return value ? shared::parse_iso_ms(*value) : std::nullopt;
}

//結果の返っていない指令
void describe_waiting(Item& item, const cron::Delivery& delivery, std::int64_t limit_minutes, std::int64_t now_ms) {
	item.since = delivery.acked_at.value_or(delivery.last_sent_at);
	item.due_at = cron::deadline(delivery, limit_minutes);
	const bool resent = delivery.sends > 1;
	item.condition = resent || now_ms > *item.due_at ? Condition::late : Condition::moving;
	item.who = "宛先のエージェント";
	if (delivery.acked_at) item.what = "受け取った知らせが来ました。結果を待っています。";
	else if (resent) item.what = std::to_string(delivery.sends - 1) + " 通めに返事が無く、送り直しました。" + std::to_string(cron::kMaxSends) + " 通めまで送り、それでも無ければ失敗で閉じます。";
	else item.what = "指令を送り、受け取った知らせを待っています。";
}

Item job_item(const Json& row, std::int64_t limit_minutes, std::int64_t now_ms) {
	Item item;
	const auto job = text(row, "job");
	const auto* known = cron::find_job(job);
	item.key = job + ":" + text(row, "id");
	item.label = known ? std::string(known->title) : job;
	item.code = text(row, "status");
	item.lap = number(row, "sends");
	if (item.code == "pending" || item.code == "acked") {
		describe_waiting(item, {static_cast<int>(*item.lap), number(row, "last_sent_at"), time_of(row, "acked_at")}, limit_minutes, now_ms);
		return item;
	}
	item.since = time_of(row, "finished_at");
	item.condition = Condition::resting;
	item.who = "次の時刻";
	item.what = item.code == "failed" ? "前の回は失敗で閉じました。次の時刻を待っています。" : "前の回は終わりました。次の時刻を待っています。";
	return item;
}

struct TriageDay {
	std::int64_t pending = 0;
	std::int64_t applying = 0;
};

Item triage_item(const Json& row, const TriageDay& plans, std::int64_t now_ms) {
	Item item;
	const auto date = text(row, "date");
	item.key = date;
	item.label = date + " の分";
	item.who = "Cc";
	const auto started = number(row, "started");
	if (row.at("report").is_null()) {
		item.code = "reading";
		item.since = started;
		item.due_at = started + kReadingLimitMs;
		item.condition = now_ms > *item.due_at ? Condition::late : Condition::moving;
		item.what = "Actio のタスクを読んで、分類しています。";
	} else if (plans.pending > 0) {
		item.code = "pending";
		item.condition = Condition::human;
		item.who = "管理者";
		item.what = "整理案 " + std::to_string(plans.pending) + " 件への答えを待っています。「対象を cancelled にする」か「保留する」を選びます。";
	} else if (plans.applying > 0) {
		item.code = "applying";
		item.what = "答えのあった整理案 " + std::to_string(plans.applying) + " 件を、Actio に反映しています。";
	} else {
		item.code = "finished";
		item.condition = Condition::resting;
		item.who = "次の朝 8:00";
		item.what = "この日の分は終わりました。";
	}
	return item;
}

} // namespace

std::optional<Items> read_cron_jobs(org::Tx& tx, std::int64_t limit_minutes, std::int64_t now_ms) {
	if (!tx.has_table("cron_agent_deliveries") || !tx.has_table("agent_instructions")) return std::nullopt;
	//ジョブごとに、最後に出した指令だけを見せる
	std::map<std::string, Item> last;
	for (const auto& row : tx.query("SELECT d.job AS job, d.sends AS sends, d.last_sent_at AS last_sent_at, i.id AS id, i.status AS status, i.acked_at AS acked_at, i.finished_at AS finished_at "
									"FROM cron_agent_deliveries d JOIN agent_instructions i ON i.id=d.instruction_id ORDER BY i.rowid", {}, {"sends", "last_sent_at"})) {
		last.insert_or_assign(text(row, "job"), job_item(row, limit_minutes, now_ms));
	}
	Items out;
	for (auto& [job, item] : last) out.push_back(std::move(item));
	return out;
}

std::optional<Items> read_triage(org::Tx& tx, std::int64_t now_ms) {
	if (!tx.has_table("actio_triage_days") || !tx.has_table("actio_triage_proposals")) return std::nullopt;
	std::map<std::string, TriageDay> plans;
	for (const auto& row : tx.query("SELECT date, decision, COUNT(*) AS n FROM actio_triage_proposals WHERE decision IN ('pending','approved','applying') GROUP BY date, decision", {}, {"n"})) {
		auto& day = plans[text(row, "date")];
		(text(row, "decision") == "pending" ? day.pending : day.applying) += number(row, "n");
	}
	Items out;
	bool newest = true;
	for (const auto& row : tx.query("SELECT date, started, report FROM actio_triage_days ORDER BY date DESC LIMIT 60", {}, {"started"})) {
		const auto found = plans.find(text(row, "date"));
		//前の日の分は、答えか反映が残っている物だけ
		if (newest || found != plans.end()) out.push_back(triage_item(row, found == plans.end() ? TriageDay{} : found->second, now_ms));
		newest = false;
	}
	return out;
}

} // namespace concordia::loops
