// Domain: event-feed
// @spec 出来事の一覧 / 5. 口
#include "event_feed/view.hpp"

#include "loops/definitions.hpp"
#include "loops/view.hpp"

#include <algorithm>
#include <utility>

namespace concordia::event_feed {

namespace {

Json step_json(const loops::Workflow* workflow, const Json& code) {
	if (!code.is_string()) return nullptr;
	const auto place = workflow != nullptr ? workflow->position(code.get<std::string>()) : std::nullopt;
	return {{"code", code}, {"label", place ? Json(workflow->steps[*place].label) : Json(nullptr)}};
}

Json event_json(const Row& row, const loops::Snapshot& loops) {
	const auto& event = row.event;
	auto detail = event.detail;
	auto title = row.title ? Json(*row.title) : Json(nullptr);
	if (row.card_kind) detail["cardKind"] = *row.card_kind;
	//題と名前は 1 つの欄にそろえる
	for (const auto* key : {"title", "name"}) {
		if (const auto found = detail.find(key); found != detail.end()) {
			title = std::exchange(*found, nullptr);
			detail.erase(key);
		}
	}
	if (event.origin == Origin::loops) {
		const auto id = detail.value("workflow", std::string());
		const auto* workflow = loops::find_workflow(id);
		detail["workflowTitle"] = workflow != nullptr ? Json(workflow->title) : Json(nullptr);
		detail["from"] = step_json(workflow, detail.value("from", Json(nullptr)));
		detail["to"] = step_json(workflow, detail.value("to", Json(nullptr)));
		if (const auto* run = loops::find_run(loops, id, event.subject)) title = run->item.label;
	}
	return {{"id", std::to_string(row.seq)}, {"at", event.at}, {"exact", event.exact}, {"kind", event.kind}, {"origin", std::string(rule_of(event.origin).name)}, {"project", org::or_null(event.project)}, {"site", org::or_null(event.site)},
		{"subject", event.subject}, {"title", std::move(title)}, {"detail", std::move(detail)}};
}

} // namespace

std::string_view name_of(Source value) {
	switch (value) {
	case Source::on: return "on";
	case Source::not_granted: return "not_granted";
	case Source::not_yours: return "not_yours";
	case Source::unreadable: return "unreadable";
	case Source::off: break;
	}
	return "off";
}

Json page_json(const Page& page, const std::map<Origin, Source>& sources, std::int64_t keep_days, const std::function<loops::Snapshot()>& loops) {
	const bool moves = std::ranges::any_of(page.rows, [](const Row& row) { return row.event.origin == Origin::loops; });
	const auto running = moves && loops ? loops() : loops::Snapshot{};
	Json events = Json::array();
	for (const auto& row : page.rows) events.push_back(event_json(row, running));
	Json list = Json::array();
	for (const auto& rule : origin_rules()) {
		const auto found = sources.find(rule.origin);
		Json kinds = Json::array();
		for (const auto kind : rule.kinds) kinds.push_back(std::string(kind));
		list.push_back({{"origin", std::string(rule.name)}, {"state", std::string(name_of(found == sources.end() ? Source::off : found->second))}, {"grant", std::string(rule.grant)}, {"kinds", std::move(kinds)}});
	}
	return {{"events", std::move(events)}, {"cursor", page.cursor.text()}, {"more", page.more}, {"continued", page.continued}, {"sources", std::move(list)}, {"keepDays", keep_days}};
}

} // namespace concordia::event_feed
