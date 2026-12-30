// Domain: service-hub
#include "hub/attention_tracker.hpp"

#include <set>

namespace concordia::hub {

namespace {

bool same_content(const Attention& a, const Attention& b) {
	return a.kind == b.kind && a.title == b.title && a.since_ms == b.since_ms && a.link == b.link && a.owner == b.owner;
}

} // namespace

std::vector<CardEvent> AttentionTracker::observe(const std::string& service_code, const std::vector<Attention>& items) {
	std::vector<CardEvent> events;
	std::set<std::string> seen;
	for (const auto& item : items) {
		seen.insert(item.id);
		const auto key = std::make_pair(service_code, item.id);
		const auto it = open_.find(key);
		if (it == open_.end()) {
			open_.emplace(key, OpenCard{service_code, item, 0});
			events.push_back(CardEvent{CardEvent::Kind::open, service_code, item});
			continue;
		}
		it->second.missing_reads = 0;
		if (!same_content(it->second.attention, item)) {
			it->second.attention = item;
			events.push_back(CardEvent{CardEvent::Kind::update, service_code, item});
		}
	}
	for (auto it = open_.begin(); it != open_.end();) {
		if (it->first.first != service_code || seen.count(it->first.second) != 0) {
			++it;
			continue;
		}
		if (++it->second.missing_reads >= kCloseAfterMissingReads) {
			events.push_back(CardEvent{CardEvent::Kind::close, service_code, it->second.attention});
			it = open_.erase(it);
		} else {
			++it;
		}
	}
	return events;
}

void AttentionTracker::seed(const std::string& service_code, const Attention& attention) {
	open_.try_emplace(std::make_pair(service_code, attention.id), OpenCard{service_code, attention, 0});
}

std::vector<OpenCard> AttentionTracker::open_cards() const {
	std::vector<OpenCard> out;
	for (const auto& [key, card] : open_) out.push_back(card);
	return out;
}

std::vector<OpenCard> AttentionTracker::open_cards(const std::string& service_code) const {
	std::vector<OpenCard> out;
	for (const auto& [key, card] : open_) {
		if (key.first == service_code) out.push_back(card);
	}
	return out;
}

std::vector<CardEvent> AttentionTracker::forget_service(const std::string& service_code) {
	std::vector<CardEvent> events;
	for (auto it = open_.begin(); it != open_.end();) {
		if (it->first.first == service_code) {
			events.push_back(CardEvent{CardEvent::Kind::close, service_code, it->second.attention, "service_removed"});
			it = open_.erase(it);
		} else {
			++it;
		}
	}
	return events;
}

} // namespace concordia::hub
