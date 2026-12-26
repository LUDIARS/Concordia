// Domain: daily-goal-run
// 日のまとめを Memoria の日記とノートへ書く口 (TS 版 src/daily-goal-run/memoria-journal.ts)。
// 結果は 3 通り: 書けた・届いて断られた (4xx)・分からない (通信の失敗と 5xx。確かめてからもう一度送る)。
// Thread-safety: thread-safe (値を持つだけ)
#pragma once
#include <lapilli/http/client.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::daily_goals {

inline constexpr const char* kJournalSource = "concordia-daily-goal";

struct JournalResult {
	enum class Kind { ok, rejected, unknown };
	Kind kind = Kind::ok;
	std::string error;
	bool exists = false;	//日記の節があるか (照合のとき)
	std::optional<std::string> note_id;
	std::optional<std::string> url;
};

struct Journal {
	//その日の日記の「デイリーゴール」節を置き換える。日記のほかの欄は変わらない
	std::function<JournalResult(const std::string& date, const std::string& title, const std::string& markdown)> put_diary;
	std::function<JournalResult(const std::string& date)> check_diary;
	//同じ日のノートがあれば、作らずにそれを返す (external_id で決まる)
	std::function<JournalResult(const std::string& date, const std::string& title, const std::string& markdown)> create_note;
};

using JournalFetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
Journal memoria_journal(std::string base_url, JournalFetch fetch);

} // namespace concordia::daily_goals
