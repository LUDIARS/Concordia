// Domain: control-cards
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

//人間の捌き (TS 版 CardTriagePatch)。外側の optional が「書く」、内側の nullopt が NULL
struct CardTriagePatch {
	std::optional<std::string> priority;
	std::optional<std::optional<std::string>> assignee;
	std::optional<std::optional<std::int64_t>> remind_at;
	std::optional<std::optional<std::string>> reminder_text;
	std::optional<std::optional<std::string>> card_group;
	//空のときだけ埋める (TS 版 COALESCE(NULLIF(human_action, ''), ?))
	std::optional<std::string> human_action;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。例外は set_opened_listener で、複数の糸が使い始める前に置く。再入: opened_listener は鍵を外してから呼ぶので、そこから呼び返してよい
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
	//人間の捌き (TS 版 triage)。開いていなければ nullopt
	std::optional<ControlCard> triage(const std::string& id, const CardTriagePatch& patch, const std::string& triaged_by, std::int64_t now);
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

//人が Web から行う捌きと「済み」 (TS 版 ControlCardsService の triage・markDone)。
//「済み」で閉じられるのはカードが解決状態を持つ出所だけ (human-command と kaizen-proposal、CC-V5-INV-02)。
//ほかの出所は not_owned (出所で解決する)。has_proposal は、その source_key の起動の提案があるか (あるカイゼンのカードは実装カードの側で解決する)
struct HumanCardUpdate {
	enum class Kind { updated, not_found, closed, not_owned };
	Kind kind = Kind::not_found;
	std::optional<ControlCard> card;
};
HumanCardUpdate triage_card(ControlCardRepository& repo, const std::string& id, const CardTriagePatch& patch, const std::string& actor,
	std::int64_t now, bool by_ai = false);
HumanCardUpdate mark_card_done(ControlCardRepository& repo, const std::string& id, const std::string& actor, std::int64_t now,
	const std::function<bool(const std::string& source_key)>& has_proposal = {});

} // namespace concordia::control_cards
