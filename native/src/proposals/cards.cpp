// Domain: governance
#include "proposals/cards.hpp"

#include "shared/text.hpp"

#include <map>
#include <set>

namespace concordia::proposals {

namespace {

constexpr const char* kHumanAction = "実装カードで工程を選んで実行または見送りする";
constexpr const char* kResolved = "source_resolved";

const std::map<std::string, std::string>& card_kinds() {
	static const std::map<std::string, std::string> kinds = {{"owner-task", "owner-task"}, {"kaizen-fix", "kaizen-proposal"}, {"agent-request", "agent-proposal"}};
	return kinds;
}

} // namespace

std::string card_source(const std::string& kind) {
	const auto it = card_kinds().find(kind);
	return it == card_kinds().end() ? std::string() : it->second;
}

void sync_cards(control_cards::ControlCardRepository& cards, org::Store& store, const std::function<std::string()>& new_id, std::int64_t now, const std::string& link) {
	for (const auto& [kind, card_kind] : card_kinds()) {
		std::vector<control_cards::CardSourceItem> items;
		std::set<std::string> resolved;
		for (const auto& row : card_rows(store, kind)) {
			const auto key = row.at("source_key").get<std::string>();
			if (row.at("state") != Json("pending")) {
				resolved.insert(key);
				continue;
			}
			control_cards::CardSourceItem item;
			item.source_kind = card_kind;
			item.source_key = key;
			item.summary = shared::clip_text(row.at("title").get<std::string>(), control_cards::kSummaryMaxChars);
			item.human_action = kHumanAction;
			item.raised_at = row.at("created_at").get<std::int64_t>();
			item.project = org::text_of(row, "project");
			item.link = link;
			items.push_back(std::move(item));
		}
		if (card_kind != "kaizen-proposal") {
			control_cards::sync_source_cards(cards, card_kind, items, new_id, now, kResolved);
			continue;
		}
		//カードが正本の出所なので、行のあるものだけを閉じる
		for (const auto& item : items) {
			const auto existing = cards.find_by_source(card_kind, item.source_key);
			if (!existing || existing->state == control_cards::CardState::closed) cards.open(new_id(), item, now);
			else if (existing->state == control_cards::CardState::open) cards.refresh(existing->id, item, now);
		}
		for (const auto& card : cards.list_open_by_kind_prefix(card_kind)) {
			if (card.source_kind == card_kind && resolved.count(card.source_key) > 0) cards.close(card.id, kResolved, now);
		}
	}
}

} // namespace concordia::proposals
