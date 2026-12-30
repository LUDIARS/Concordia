// Domain: auto-loop
// オートループの日報。4:00 (日本時間) で締めた日の件数を、報告チャンネル (houkoku_channel_id) へ 1 度だけ送る。
// 出すのはプロジェクトごとの件数だけ。作業の題は Nexus から集めていない (個人の作業も混ざるため)。
// Thread-safety: deliver は 1 本の糸から。文の組み立ては純関数。
#pragma once
#include "auto_loop/store.hpp"
#include "notify/discord_rest.hpp"

#include <functional>
#include <optional>
#include <string>

namespace concordia::auto_loop {

std::string report_text(const Store::DayCounts& counts);

class Reporter {
public:
	struct Deps {
		const notify::DiscordRest* rest = nullptr;
		std::function<std::optional<std::string>()> channel_id;
		std::function<void(const std::string&)> log;
	};
	Reporter(Store& store, Deps deps) : store_(store), deps_(std::move(deps)) {}
	//まだ送っていない日報を送る。前の送信の結果が分からなければ、投稿の履歴と照らしてから送り直す
	void deliver();

private:
	enum class Found { Yes, No, Unknown };
	struct Search {
		Found found = Found::Unknown;
		std::string message_id;
	};
	void send_once(const std::string& key, const std::string& marker, const std::function<std::optional<std::string>(const std::string& channel_id)>& send);
	Search search(const std::string& channel_id, std::int64_t started_at, const std::string& marker);
	std::optional<std::string> post(const std::string& channel_id, const std::string& key, const std::string& content, const std::optional<std::string>& file_name, const std::string& file) const;

	Store& store_;
	Deps deps_;
	std::optional<std::string> bot_id_;
};

} // namespace concordia::auto_loop
