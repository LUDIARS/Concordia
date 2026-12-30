// Domain: discord-relay-health
#include "relay_health/send_log.hpp"

#include <algorithm>

namespace concordia::relay_health {

namespace {

constexpr std::string_view kChannels = "/channels/";

struct Target {
	std::string channel_id;
	std::string message_id;	//書き換えのときだけ
};

//POST /channels/:id/messages・/channels/:id/threads・/channels/:id/messages/:mid/threads と PATCH /channels/:id/messages/:mid
std::optional<Target> target_of(const std::string& method, std::string_view path) {
	path = path.substr(0, path.find('?'));
	if (!path.starts_with(kChannels)) return std::nullopt;
	path.remove_prefix(kChannels.size());
	const auto slash = path.find('/');
	const auto channel = path.substr(0, slash);
	if (slash == std::string_view::npos || !notify::is_snowflake(channel)) return std::nullopt;
	const auto rest = path.substr(slash + 1);
	constexpr std::string_view kMessages = "messages/";
	const auto message = rest.starts_with(kMessages) ? rest.substr(kMessages.size()) : std::string_view();
	if (method == "PATCH" && notify::is_snowflake(message)) return Target{std::string(channel), std::string(message)};
	if (method != "POST") return std::nullopt;
	const bool thread = message.ends_with("/threads") && notify::is_snowflake(message.substr(0, message.size() - 8));
	return rest == "messages" || rest == "threads" || thread ? std::optional(Target{std::string(channel), {}}) : std::nullopt;
}

std::vector<DropCounts> sorted(const std::map<std::string, DropCounts>& counts) {
	std::vector<DropCounts> out;
	for (const auto& [reason, entry] : counts) out.push_back(entry);
	std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.count > b.count; });
	return out;
}

} // namespace

std::string failure_detail(int status, const std::optional<std::int64_t>& code) {
	if (status == 0) return "no_response";
	return "http=" + std::to_string(status) + (code ? " code=" + std::to_string(*code) : "");
}

SendLog::Row& SendLog::touch(const std::string& channel_id) {
	if (const auto it = index_.find(channel_id); it != index_.end()) {
		rows_.splice(rows_.end(), rows_, it->second);
		return *it->second;
	}
	rows_.push_back(Row{channel_id, {}, {}, {}, {}, std::nullopt});
	index_[channel_id] = std::prev(rows_.end());
	if (rows_.size() > max_channels_) {
		index_.erase(rows_.front().id);
		rows_.pop_front();
	}
	return rows_.back();
}

bool SendLog::count(Row& row, const std::string& reason, const std::string& detail, std::int64_t now) {
	auto& entry = row.drops[reason];
	entry.reason = reason;
	++entry.count;
	entry.last_at = now;
	entry.last_detail = detail;
	const auto logged = row.logged.find(reason);
	if (logged != row.logged.end() && now - logged->second < kDropLogIntervalMs) return false;
	row.logged[reason] = now;
	return true;
}

void SendLog::observe(const notify::DiscordCallNote& note) {
	const auto target = target_of(note.method, note.path);
	//消えた投稿の書き換えは、送る側が新しい投稿で送り直す
	if (!target || (!note.ok && !target->message_id.empty() && note.code == notify::kDiscordUnknownMessage)) return;
	const auto now = now_ms_();
	const bool edit = !target->message_id.empty();
	const char* reason = edit ? "edit_failed" : "send_failed";
	const auto detail = failure_detail(note.status, note.code);
	bool should_log = false;
	{
		const std::lock_guard lock(mutex_);
		auto& row = touch(target->channel_id);
		if (note.ok) {
			row.last_delivered_ts = now / 1000;
			row.failed_edits.erase(target->message_id);
			//後の送信が届いたので、その前の失敗は滞りではない。いつまでも持たない
			std::erase_if(row.failed_sends, [&](const auto& message) { return now / 1000 - message.ts > kWindowSec; });
			return;
		}
		if (edit) {
			//失敗が窓より長く続いているなら、今の滞りとして数え直す
			const auto known = row.failed_edits.try_emplace(target->message_id, ExpectedMessage{++next_id_, now / 1000, std::nullopt}).first;
			if (now / 1000 - known->second.ts > kWindowSec) known->second.ts = now / 1000;
		} else row.failed_sends.push_back({++next_id_, now / 1000, std::nullopt});
		if (row.failed_sends.size() > kMaxFailedSends) row.failed_sends.erase(row.failed_sends.begin());
		if (row.failed_edits.size() > kMaxFailedSends) row.failed_edits.erase(row.failed_edits.begin());
		should_log = count(row, reason, detail, now);
	}
	if (should_log && log_) log_(std::string("relay-health: delivery dropped reason=") + reason + " channel=" + target->channel_id + " detail=" + detail);
}

std::vector<SendLog::Channel> SendLog::channels() {
	const std::lock_guard lock(mutex_);
	std::vector<Channel> out;
	for (const auto& row : rows_) {
		auto undelivered = row.failed_sends;
		for (const auto& [id, message] : row.failed_edits) undelivered.push_back(message);
		out.push_back({row.id, std::move(undelivered), row.last_delivered_ts});
	}
	return out;
}

std::vector<DropCounts> SendLog::drops(const std::string& channel_id) {
	const std::lock_guard lock(mutex_);
	const auto it = index_.find(channel_id);
	return it == index_.end() ? std::vector<DropCounts>{} : sorted(it->second->drops);
}

std::vector<DropCounts> SendLog::totals() {
	const std::lock_guard lock(mutex_);
	std::map<std::string, DropCounts> merged;
	for (const auto& row : rows_) {
		for (const auto& [reason, entry] : row.drops) {
			auto& total = merged[reason];
			total.reason = reason;
			total.count += entry.count;
			if (entry.last_at >= total.last_at) total.last_detail = entry.last_detail;
			total.last_at = std::max(total.last_at, entry.last_at);
		}
	}
	return sorted(merged);
}

} // namespace concordia::relay_health
