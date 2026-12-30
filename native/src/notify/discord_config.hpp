// Domain: chat-platforms
// Discord の Bot の設定と台帳の key/value (TS 版 discord_config 表と同じ形・同じキー)。
// 本社のキーは前置き無し (TS 版 makeDiscordConfigRepo(db, "") と同じ)。入れ替え (P10) の後も TS 版の台帳をそのまま読める。
#pragma once
#include <lapilli/sqlite.hpp>

#include <mutex>
#include <optional>
#include <string>

namespace concordia::notify {

void ensure_discord_config_schema(lapilli::sqlite::Database& db);

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class DiscordConfigRepository {
public:
	explicit DiscordConfigRepository(lapilli::sqlite::Database db);
	std::optional<std::string> get(const std::string& key);
	void set(const std::string& key, const std::string& value);
	//今の値が expected (nullopt は「無い」) のときだけ value に書き換える (nullopt は消す)。書いたら true (TS 版 compareAndSwap)
	bool compare_and_swap(const std::string& key, const std::optional<std::string>& expected, const std::optional<std::string>& value);

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

} // namespace concordia::notify
