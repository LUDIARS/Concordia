// Domain: service-hub
#include "hub/hub_card_sink.hpp"

#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <exception>

namespace concordia::hub {

using control_cards::CardKind;
using control_cards::CardSourceItem;

control_cards::CardSourceItem to_card_item(const std::string& service_code, const Attention& attention) {
	CardSourceItem item;
	item.source_kind = std::string(kHubSourcePrefix) + service_code;
	item.source_key = attention.id;
	//人の判断だけが判断カード。人の作業と失敗 (人が見ないと進まない) は作業カード
	item.card_kind = attention.kind == AttentionKind::human_judgment ? CardKind::human_judgment : CardKind::human_action;
	item.summary = shared::clip_text(attention.title, control_cards::kSummaryMaxChars);
	item.raised_at = attention.since_ms;
	item.link = attention.link;
	item.owner_user_id = attention.owner;
	return item;
}

DbCardSink::DbCardSink(control_cards::ControlCardRepository& repo, Clock clock, IdGen id, Log log)
	: repo_(repo), clock_(std::move(clock)), id_(std::move(id)), log_(std::move(log)) {}

void DbCardSink::apply(const CardEvent& event) {
	const CardSourceItem item = to_card_item(event.service_code, event.attention);
	try {
		const std::int64_t now = clock_();
		switch (event.kind) {
		case CardEvent::Kind::open:
			repo_.open(id_(), item, now);
			break;
		case CardEvent::Kind::update: {
			const auto card = repo_.find_by_source(item.source_kind, item.source_key);
			//覚え直したあとで DB から消えていたら作り直す
			if (!card) repo_.open(id_(), item, now);
			else if (card->state == control_cards::CardState::open) repo_.refresh(card->id, item, now);
			break;
		}
		case CardEvent::Kind::close: {
			const auto card = repo_.find_by_source(item.source_kind, item.source_key);
			if (card) repo_.close(card->id, event.close_reason, now);
			break;
		}
		}
	} catch (const std::exception& error) {
		if (log_) log_("hub card write failed for " + item.source_kind + ": " + error.what());
	}
}

RestoreResult restore_hub_cards(HubBoard& board, control_cards::ControlCardRepository& repo, std::int64_t now) {
	RestoreResult result;
	for (const auto& card : repo.list_open_by_kind_prefix(kHubSourcePrefix)) {
		const std::string code = card.source_kind.substr(std::char_traits<char>::length(kHubSourcePrefix));
		Attention attention;
		attention.id = card.source_key;
		//失敗と人の作業は DB では同じ作業カード。最初の読み取りで実際の種類に直る
		attention.kind = card.card_kind == CardKind::human_judgment ? AttentionKind::human_judgment : AttentionKind::human_action;
		attention.title = card.summary;
		attention.since_ms = card.raised_at;
		attention.since = shared::format_iso_ms(card.raised_at);
		attention.link = card.link;
		attention.owner = card.owner_user_id;
		if (board.seed(code, attention)) {
			++result.restored;
		} else if (repo.close(card.id, "service_removed", now)) {
			++result.closed;
		}
	}
	return result;
}

} // namespace concordia::hub
