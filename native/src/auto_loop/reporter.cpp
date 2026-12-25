// Domain: auto-loop
#include "auto_loop/reporter.hpp"

#include "auto_loop/business_day.hpp"
#include "shared/number_text.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <array>
#include <utility>

namespace concordia::auto_loop {

using org::Json;

namespace {

constexpr std::int64_t kRetryMs = 2 * 60'000;
constexpr int kPageLimit = 100;
constexpr int kMaxPages = 10;
constexpr std::size_t kInlineReportMax = 1700;

//日報に出す順
constexpr std::array<std::pair<const char*, const char*>, 8> kKinds = {{{"claimed", "始めた"}, {"completed", "完了"}, {"already_done", "実装済みと判定"}, {"failed", "失敗"}, {"timed_out", "打ち切り"},
	{"returned", "始めずに返した"}, {"unknown", "結果が不明"}, {"released", "人が空けた"}}};

} // namespace

std::string report_text(const Store::DayCounts& counts) {
	std::vector<std::string> lines;
	for (const auto& [project, kinds] : counts) {
		std::vector<std::string> parts;
		for (const auto& [kind, label] : kKinds) {
			if (const auto it = kinds.find(kind); it != kinds.end() && it->second > 0) parts.push_back(std::string(label) + " " + std::to_string(it->second));
		}
		if (!parts.empty()) lines.push_back("[" + project + "] " + lapilli::text::js_join(parts, "・"));
	}
	return lapilli::text::js_join(lines, "\n");
}

Reporter::Search Reporter::search(const std::string& channel_id, std::int64_t started_at, const std::string& marker) {
	if (!bot_id_) bot_id_ = deps_.rest->current_user_id();
	if (!bot_id_) return {};
	std::string before;
	for (int page = 0; page < kMaxPages; ++page) {
		const auto got = deps_.rest->call("GET", "/channels/" + channel_id + "/messages?limit=" + std::to_string(kPageLimit) + (before.empty() ? "" : "&before=" + before), std::nullopt);
		if (!got.ok || !got.body || !got.body->is_array()) return {};
		for (const auto& message : *got.body) {
			const auto id = org::text_of(message, "id").value_or("");
			const auto author = message.contains("author") ? org::text_of(message.at("author"), "id") : std::nullopt;
			if (author == bot_id_ && org::text_of(message, "content").value_or("").starts_with(marker)) return {Found::Yes, id};
			before = id;
		}
		if (got.body->size() < static_cast<std::size_t>(kPageLimit)) return {Found::No, ""};
		//Discord の ID は作られた時刻を含む
		if (!notify::is_snowflake(before)) return {};
		const auto created = static_cast<std::int64_t>(shared::require_integer<unsigned long long>(before) >> 22) + 1420070400000LL;
		if (created < started_at - 60'000) return {Found::No, ""};
	}
	//前の試行の時刻まで届かなかった。二重に送るより待つ
	return {};
}

void Reporter::send_once(const std::string& key, const std::string& marker, const std::function<std::optional<std::string>(const std::string&)>& send) {
	const auto old = store_.delivery(key);
	if (old && old->message_id) return;
	const auto channel = old ? std::optional(old->channel_id) : deps_.channel_id();
	if (!channel || !notify::is_snowflake(*channel)) return;
	if (old) {
		const auto now = store_.clock().now_ms();
		if (now - old->started_at < kRetryMs) return;
		const auto seen = search(*channel, old->started_at, marker);
		if (seen.found == Found::Yes) return store_.delivered(key, seen.message_id);
		if (seen.found == Found::Unknown || !store_.retry_delivery(key, old->started_at)) return;
	} else if (!store_.reserve_delivery(key, *channel)) {
		return;
	}
	if (const auto id = send(*channel)) store_.delivered(key, *id);
	else if (deps_.log) deps_.log("auto-loop: the Discord report was not confirmed (" + key + ")");
}

std::optional<std::string> Reporter::post(const std::string& channel_id, const std::string& key, const std::string& content, const std::optional<std::string>& file_name, const std::string& file) const {
	Json payload{{"content", content}, {"allowed_mentions", Json{{"parse", Json::array()}}}, {"nonce", lapilli::crypto::sha256_hex("auto-loop:" + channel_id + ":" + key).substr(0, 24)}, {"enforce_nonce", true}};
	const auto path = "/channels/" + channel_id + "/messages";
	notify::DiscordCallResult sent;
	if (file_name) {
		payload["attachments"] = Json::array({Json{{"id", 0}, {"filename", *file_name}}});
		sent = deps_.rest->call_multipart("POST", path, payload, {{"files[0]", *file_name, "text/plain; charset=utf-8", file}});
	} else {
		sent = deps_.rest->call("POST", path, payload);
	}
	return sent.ok && sent.body ? org::text_of(*sent.body, "id") : std::nullopt;
}

void Reporter::deliver() {
	if (!deps_.rest) return;
	for (const auto& date : store_.report_dates(business_date(store_.clock().now_ms()))) {
		const auto marker = "オートループ日報 " + date;
		send_once("day:" + date, marker, [&](const std::string& channel) {
			auto body = report_text(store_.day(date));
			if (body.empty()) body = "処理したタスクは 0 件でした。";
			if (lapilli::text::js_length(body) < kInlineReportMax) return post(channel, date, marker + "\n\n" + body, std::nullopt, "");
			return post(channel, date, marker, "auto-loop-" + date + ".txt", body);
		});
	}
}

} // namespace concordia::auto_loop
