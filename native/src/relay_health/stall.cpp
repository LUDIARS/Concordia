// Domain: discord-relay-health
#include "relay_health/stall.hpp"

#include <algorithm>
#include <limits>
#include <tuple>

namespace concordia::relay_health {

namespace {

template <class T>
Json or_null(const std::optional<T>& value) {
	return value ? Json(*value) : Json(nullptr);
}

int rank_of(const std::string& state) { return state == "stalled" ? 0 : state == "pending" ? 1 : 2; }

std::string joined(const std::vector<std::string>& values, const char* separator) {
	std::string out;
	for (const auto& value : values) out += (out.empty() ? "" : separator) + value;
	return out;
}

} // namespace

Judgement judge(std::int64_t now_sec, const std::vector<ExpectedMessage>& expected, const std::optional<std::int64_t>& last_delivered_ts) {
	std::vector<ExpectedMessage> undelivered;
	for (const auto& message : expected) {
		if (!message.delivered_ts && now_sec - message.ts <= kWindowSec) undelivered.push_back(message);
	}
	Judgement out;
	if (undelivered.empty()) return out;
	std::sort(undelivered.begin(), undelivered.end(), [](const auto& a, const auto& b) { return std::tie(a.ts, a.id) < std::tie(b.ts, b.id); });
	//未配達より後に何かが届いていれば、送り口は生きている
	const auto blocked = std::find_if(undelivered.begin(), undelivered.end(), [&](const auto& message) { return !last_delivered_ts || *last_delivered_ts < message.ts; });
	out.skipped = blocked - undelivered.begin();
	const bool alive = blocked == undelivered.end();
	const auto& oldest = alive ? undelivered.front() : *blocked;
	out.undelivered = static_cast<std::int64_t>(undelivered.size()) - (alive ? 0 : out.skipped);
	out.oldest_id = oldest.id;
	out.oldest_ts = oldest.ts;
	if (!alive) out.state = now_sec - oldest.ts > kGraceSec ? "stalled" : "pending";
	return out;
}

void sort_surfaces(std::vector<Surface>& surfaces) {
	const auto key = [](const Surface& s) { return std::pair(rank_of(s.judged.state), s.judged.oldest_ts.value_or(std::numeric_limits<std::int64_t>::max())); };
	std::stable_sort(surfaces.begin(), surfaces.end(), [&](const auto& a, const auto& b) { return key(a) < key(b); });
}

Json snapshot_json(const std::vector<Surface>& surfaces, const Json& totals, std::int64_t now_sec) {
	Json summary{{"ok", 0}, {"pending", 0}, {"stalled", 0}};
	Json rows = Json::array();
	for (const auto& s : surfaces) {
		summary[s.judged.state] = summary[s.judged.state].get<int>() + 1;
		rows.push_back(Json{{"state", s.judged.state}, {"undelivered", s.judged.undelivered}, {"oldestUndeliveredId", or_null(s.judged.oldest_id)},
			{"oldestUndeliveredTs", or_null(s.judged.oldest_ts)}, {"skippedBeforeDelivery", s.judged.skipped}, {"sessionId", s.id}, {"label", s.label},
			{"channelId", or_null(s.channel_id)}, {"lastDeliveredTs", or_null(s.last_delivered_ts)}, {"drops", s.drops}, {"likelyReasons", s.reasons}});
	}
	return Json{{"generatedAt", now_sec}, {"graceSec", kGraceSec}, {"windowSec", kWindowSec}, {"summary", summary}, {"sessions", rows}, {"totals", totals}};
}

std::string notice_text(const std::vector<Surface>& surfaces, std::int64_t now_sec) {
	std::vector<std::string> lines{"⚠️ Discord への配達が止まっています (" + std::to_string(surfaces.size()) + " 件)"};
	const auto shown = std::min(surfaces.size(), kNoticeMaxLines);
	for (std::size_t i = 0; i < shown; ++i) {
		const auto& s = surfaces[i];
		const auto channel = s.channel_id ? "<#" + *s.channel_id + ">" : std::string();
		const auto name = s.label.empty() ? channel : channel.empty() ? s.label : s.label + " (" + channel + ")";
		const auto minutes = s.judged.oldest_ts ? std::max<std::int64_t>(0, (now_sec - *s.judged.oldest_ts) / 60) : 0;
		lines.push_back("- " + name + ": 未配達 " + std::to_string(s.judged.undelivered) + " 件、最古は " + std::to_string(minutes) + " 分前。理由の分類: " + joined(s.reasons, ", "));
	}
	if (surfaces.size() > shown) lines.push_back("- ほか " + std::to_string(surfaces.size() - shown) + " 件");
	lines.push_back("確認: GET /v1/discord/relay-health");
	return joined(lines, "\n");
}

std::vector<std::string> NoticeLedger::select(const std::vector<std::string>& stalled) {
	std::erase_if(entries_, [&](const auto& entry) { return std::find(stalled.begin(), stalled.end(), entry.first) == stalled.end(); });
	std::vector<std::string> out;
	for (const auto& id : stalled) {
		const auto it = entries_.find(id);
		if (it == entries_.end() || (!it->second.notified && it->second.attempts < kNoticeMaxAttempts)) out.push_back(id);
	}
	return out;
}

void NoticeLedger::settle(const std::vector<std::string>& ids, bool posted) {
	for (const auto& id : ids) {
		auto& entry = entries_[id];
		entry.notified = posted;
		++entry.attempts;
	}
}

} // namespace concordia::relay_health
