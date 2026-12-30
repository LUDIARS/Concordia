// Domain: request-desk
#include "desk/cards.hpp"

#include <lapilli/url.hpp>

#include <set>

namespace concordia::desk {

using control_cards::CardKind;
using control_cards::CardState;

control_cards::CardSourceItem desk_card_item(const DeskRequest& request, const std::function<std::string(const std::string& path)>& web_url) {
	const bool project = request.routing_issue == "project";
	control_cards::CardSourceItem item;
	item.source_kind = std::string(project ? kProjectSelectionSource : kRoutingIssueSource);
	item.source_key = "desk:" + request.id;
	item.card_kind = project ? CardKind::human_judgment : CardKind::human_action;
	item.summary = request.error.value_or("依頼の状況を確認する");
	item.raised_at = request.created_at;
	item.project = request.project_code;
	item.link = web_url("/desk?request=" + lapilli::url::encode_uri_component(request.id));
	return item;
}

bool is_desk_card(const control_cards::ControlCard& card) {
	return (card.source_kind == kProjectSelectionSource || card.source_kind == kRoutingIssueSource) && card.source_key.rfind("desk:", 0) == 0;
}

std::string desk_request_id_of(const control_cards::ControlCard& card) {
	return is_desk_card(card) ? card.source_key.substr(5) : std::string();
}

std::vector<DeskCardChange> sync_desk_cards(control_cards::ControlCardRepository& cards, DeskRepository& desk,
	const std::function<std::string(const std::string& path)>& web_url, const std::function<std::string()>& new_id, std::int64_t now) {
	std::vector<DeskCardChange> changes;
	const auto issues = desk.routing_issues();
	for (const auto kind : {kProjectSelectionSource, kRoutingIssueSource}) {
		std::set<std::string> listed;
		for (const auto& request : issues) {
			const auto item = desk_card_item(request, web_url);
			if (item.source_kind != kind) continue;
			listed.insert(item.source_key);
			const auto existing = cards.find_by_source(item.source_kind, item.source_key);
			if (!existing || existing->state == CardState::closed) {
				auto card = cards.open(new_id(), item, now);
				if (card.state == CardState::open) changes.push_back({"opened", std::move(card)});
			} else if (existing->state == CardState::open) {
				cards.refresh(existing->id, item, now);
			}
		}
		for (const auto& card : cards.list_open_by_kind_prefix(std::string(kind))) {
			if (card.source_kind != kind || listed.count(card.source_key) > 0) continue;
			if (cards.close(card.id, "source_resolved", now)) {
				if (auto closed = cards.find(card.id)) changes.push_back({"closed", std::move(*closed)});
			}
		}
	}
	return changes;
}

} // namespace concordia::desk
