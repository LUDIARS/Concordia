// Domain: service-hub
#include "hub/hub_board.hpp"

#include "shared/iso_time.hpp"

namespace concordia::hub {

using lapilli::Json;

bool can_see(const Viewer& viewer, const std::optional<std::string>& owner) {
	if (!owner) return true;
	if (viewer.is_admin) return true;
	return viewer.user_id && *viewer.user_id == *owner;
}

HubBoard::HubBoard(const HubConfig& config, CardSink& cards) : interval_ms_(config.interval_ms), cards_(cards) {
	for (const auto& service : config.services) {
		Row row;
		row.service = service;
		//鍵は表に持たない
		row.service.token.reset();
		rows_.push_back(std::move(row));
	}
}

std::vector<CardEvent> HubBoard::record(const std::string& service_code, ReadOutcome outcome, std::int64_t now_ms) {
	std::vector<CardEvent> events;
	{
		const std::lock_guard lock(mutex_);
		Row* row = nullptr;
		for (auto& candidate : rows_) {
			if (candidate.service.code == service_code) row = &candidate;
		}
		if (row == nullptr) return events;
		//応答の code が設定と違うなら、型に合わないものとして扱う
		if (outcome.status && outcome.status->service.code != service_code) {
			outcome.error = "invalid: service.code does not match";
			outcome.status.reset();
		}
		row->last_read_ms = now_ms;
		row->error = outcome.status ? std::string() : outcome.error;
		row->last = std::move(outcome.status);
		const DisplayState state = decide_display_state(row->last, now_ms, interval_ms_);
		if (is_current(state)) events = tracker_.observe(service_code, row->last->attention);
	}
	for (const auto& event : events) cards_.apply(event);
	return events;
}

std::vector<HubBoard::Sight> HubBoard::sights(std::int64_t now_ms) const {
	const std::lock_guard lock(mutex_);
	std::vector<Sight> out;
	for (const auto& row : rows_) {
		if (row.last_read_ms) out.push_back({row.service.code, row.service.name, decide_display_state(row.last, now_ms, interval_ms_)});
	}
	return out;
}

DisplayState HubBoard::display_state(const std::string& service_code, std::int64_t now_ms) const {
	const std::lock_guard lock(mutex_);
	for (const auto& row : rows_) {
		if (row.service.code == service_code) return decide_display_state(row.last, now_ms, interval_ms_);
	}
	return DisplayState::unreachable;
}

bool HubBoard::seed(const std::string& service_code, const Attention& attention) {
	const std::lock_guard lock(mutex_);
	for (const auto& row : rows_) {
		if (row.service.code == service_code) {
			tracker_.seed(service_code, attention);
			return true;
		}
	}
	return false;
}

std::vector<OpenCard> HubBoard::open_cards() const {
	const std::lock_guard lock(mutex_);
	return tracker_.open_cards();
}

namespace {

Json attention_json(const Attention& item) {
	Json out = Json::object();
	out["id"] = item.id;
	out["kind"] = attention_kind_name(item.kind);
	out["title"] = item.title;
	out["since"] = item.since;
	out["link"] = item.link ? Json(*item.link) : Json(nullptr);
	out["owner"] = item.owner ? Json(*item.owner) : Json(nullptr);
	return out;
}

} // namespace

Json HubBoard::snapshot(const Viewer& viewer, std::int64_t now_ms) const {
	const std::lock_guard lock(mutex_);
	Json services = Json::array();
	for (const auto& row : rows_) {
		const DisplayState state = decide_display_state(row.last, now_ms, interval_ms_);
		Json item = Json::object();
		item["code"] = row.service.code;
		item["name"] = row.service.name;
		item["display"] = display_state_name(state);
		item["lastReadAt"] = row.last_read_ms ? Json(shared::format_iso_ms(*row.last_read_ms)) : Json(nullptr);
		if (state == DisplayState::unreachable) {
			item["reason"] = row.last_read_ms ? Json(row.error) : Json("not read yet");
		}
		if (state == DisplayState::stale) item["reason"] = "observedAt is older than 3 read intervals";
		//今の値として出すのは、届いて新しいときだけ (CC-HUB-INV-01)
		if (is_current(state)) {
			const HubStatus& status = *row.last;
			item["observedAt"] = status.observed_at;
			item["summary"] = status.summary;
			Json metrics = Json::array();
			for (const auto& metric : status.metrics) {
				Json m = Json::object();
				m["key"] = metric.key;
				m["label"] = metric.label;
				m["value"] = metric.value ? Json(*metric.value) : Json(nullptr);
				if (metric.unit) m["unit"] = *metric.unit;
				metrics.push_back(std::move(m));
			}
			item["metrics"] = std::move(metrics);
			if (status.service.version) item["version"] = *status.service.version;
			if (status.service.revision) item["revision"] = *status.service.revision;
			if (status.ui_link) item["ui"] = *status.ui_link;
		}
		//開いているカードは、届かない間も閉じないので出し続ける
		Json cards = Json::array();
		for (const auto& card : tracker_.open_cards(row.service.code)) {
			if (can_see(viewer, card.attention.owner)) cards.push_back(attention_json(card.attention));
		}
		item["attention"] = std::move(cards);
		services.push_back(std::move(item));
	}
	Json out = Json::object();
	out["intervalMs"] = interval_ms_;
	out["services"] = std::move(services);
	return out;
}

} // namespace concordia::hub
