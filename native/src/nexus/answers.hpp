// Domain: nexus-intake
// カードへの持ち主の回答の写し (nexus-split §6「Cc → Nexus はカードへの持ち主の回答だけ」、計画の決定 27)。
// Cc は回答を置くだけで、Nexus がポーリングで取りに来て、受け取ったら ack する。Cc から Nexus の AI は起動しない。
// 1 枚のカードにつき、まだ渡していない回答は 1 件だけ持つ (渡す前に答え直せば、新しい answer_id で置き換える)。
// 表 nexus_card_answers は C++ 版で足した表 (TS 版には無い)。接続 1 本を mutex で守る。時刻は ms。
#pragma once
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::nexus {

inline constexpr std::size_t kAnswerMaxChars = 2000;
inline constexpr std::size_t kAnswerBatch = 100;

void ensure_answer_schema(lapilli::sqlite::Database& db);

struct CardAnswer {
	std::string answer_id;
	std::string card_id;	//管制カードの ID
	std::string site_id;
	std::string nexus_card_id;	//Nexus 側のカード ID (管制カードの source_key)
	std::string answer;
	std::string answered_by;	//Cernere の利用者 ID
	std::int64_t answered_at = 0;
	std::optional<std::int64_t> delivered_at;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class AnswerRepository {
public:
	explicit AnswerRepository(lapilli::sqlite::Database db);

	//まだ渡していない回答があれば置き換え (中身が同じなら answer_id も同じ)、無ければ足す。置いた回答を返す
	CardAnswer put(const std::string& card_id, const std::string& site_id, const std::string& nexus_card_id, const std::string& answer,
		const std::string& answered_by, std::int64_t now, const std::function<std::string()>& new_id);
	//拠点へまだ渡していない回答 (古い順、最大 kAnswerBatch 件)
	std::vector<CardAnswer> pending(const std::string& site_id);
	//拠点のカード (Nexus 側の ID) への最後の回答。渡した後の物も含む
	std::optional<CardAnswer> latest(const std::string& site_id, const std::string& nexus_card_id);
	//その拠点の回答だけを渡し済みにする。渡し済みにした件数
	std::size_t ack(const std::string& site_id, const std::vector<std::string>& answer_ids, std::int64_t now);

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

} // namespace concordia::nexus
