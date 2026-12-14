// control_cards の保存 (TS 版 src/control-cards/repository.ts の写し、Hub が使う分)。
// 接続 1 本を mutex で守る (Hub の読み取りのスレッドと HTTP のスレッドから呼ぶ)。
#pragma once
#include "control_cards/card.hpp"

#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::control_cards {

class ControlCardRepository {
public:
	//ensure_schema を済ませた接続を渡す
	explicit ControlCardRepository(lapilli::sqlite::Database db);

	std::optional<ControlCard> find(const std::string& id);
	std::optional<ControlCard> find_by_source(const std::string& kind, const std::string& key);
	std::vector<ControlCard> list_open();
	//出所の種類が prefix で始まる開いたカード (Hub の hub: など)
	std::vector<ControlCard> list_open_by_kind_prefix(const std::string& prefix);
	//state 無しは開閉とも (破棄は含めない)。閉じた・破棄したものは新しい順に limit 件まで
	std::vector<ControlCard> list(std::optional<CardState> state, std::int64_t limit);
	std::int64_t count_discarded();

	//出所の 1 件からカードを作る。同じ出所のカードが閉じていれば開き直す。破棄したカードは開き直さない。
	//既定の捌き: 優先度 normal、催促は 24 時間後
	ControlCard open(const std::string& id, const CardSourceItem& item, std::int64_t now);
	//カードを新しく作った・閉じていたカードを開き直したときに呼ぶ (Web Push の知らせ、計画の決定 34)。
	//書き込みを確定して鎖を外した後に、open を呼んだ糸で呼ぶ。糸を止めないものを渡す。複数の糸が使い始める前に置く
	void set_opened_listener(std::function<void(const ControlCard&)> listener);
	//出所から得た表示情報を開いたカードに写す
	void refresh(const std::string& id, const CardSourceItem& item, std::int64_t now);
	//開いているときだけ閉じる。閉じたら true
	bool close(const std::string& id, const std::string& reason, std::int64_t now);
	//催促の予定だけを動かす (催促の送信後)。開いているカードだけ
	void reschedule(const std::string& id, std::int64_t remind_at, std::int64_t now);
	std::optional<std::int64_t> last_reminder_at(const std::string& card_id);
	void record_reminder(const std::string& card_id, std::int64_t sent_at, const std::string& channel, const std::string& text);
	std::size_t reminder_count(const std::string& card_id);

private:
	std::optional<ControlCard> find_by_source_locked(const std::string& kind, const std::string& key);
	std::optional<ControlCard> find_locked(const std::string& id);
	std::vector<ControlCard> query_locked(std::string_view sql, const std::optional<std::string>& arg, std::optional<std::int64_t> limit);

	ControlCard open_locked(const std::string& id, const CardSourceItem& item, std::int64_t now, bool& opened);

	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	std::function<void(const ControlCard&)> opened_listener_;
};

//1 つの出所 (source_kind) の未解決の一覧をカードに写す (TS 版 control-cards/card-sync.ts の 1 出所分)。
//無いカードは開き、閉じていれば開き直し、開いていれば表示を写す。破棄したカードは開き直さない。
//一覧から消えた開いたカードは close_reason で閉じる
struct SourceSyncResult {
	std::size_t opened = 0;
	std::size_t refreshed = 0;
	std::size_t closed = 0;
};
SourceSyncResult sync_source_cards(ControlCardRepository& repo, const std::string& source_kind, const std::vector<CardSourceItem>& items,
	const std::function<std::string()>& new_id, std::int64_t now, const std::string& close_reason = "source_resolved");

} // namespace concordia::control_cards
