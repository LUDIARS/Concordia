// Domain: bug-bounty
#include "bounty/events.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <tuple>

namespace concordia::bounty {

using lapilli::text::js_length;
using lapilli::text::js_trim;

namespace {

bool contains(const std::vector<std::string>& values, const std::string& value) { return std::find(values.begin(), values.end(), value) != values.end(); }

std::int64_t end_of(const Event& event) { return std::min(event.fields.ends_at, event.ended_early_at.value_or(event.fields.ends_at)); }

bool is_one_line(const std::string& text) { return text.find_first_of("\r\n`") == std::string::npos; }

std::vector<std::string> clean_codes(const std::vector<std::string>& codes) {
	std::vector<std::string> out;
	for (const auto& raw : codes) {
		const auto code = js_trim(raw);
		if (!code.empty() && !contains(out, code)) out.push_back(code);
	}
	return out;
}

Json body_of(const Event& event, std::int64_t now) {
	const auto& f = event.fields;
	return Json{{"id", event.id}, {"title", f.title}, {"starts_at", f.starts_at}, {"ends_at", f.ends_at}, {"projects", f.projects}, {"channels", f.channels}, {"guidance", f.guidance},
		{"ended_early_at", event.ended_early_at ? Json(*event.ended_early_at) : Json(nullptr)}, {"ended_by", org::or_null(event.ended_by)}, {"created_by", event.created_by},
		{"created_at", event.created_at}, {"updated_at", event.updated_at}, {"phase", event_phase(event, now)}};
}

} // namespace

const std::vector<std::string>& event_channels() {
	static const std::vector<std::string> kChannels = {"discord", "session", "cocoiru"};
	return kChannels;
}

const char* event_phase(const Event& event, std::int64_t now) {
	if (now >= end_of(event)) return "ended";
	return now < event.fields.starts_at ? "scheduled" : "open";
}

std::optional<Event> match_event(const std::vector<Event>& events, const std::optional<Project>& project, const std::string& platform, const std::optional<std::string>& wanted,
	std::int64_t now) {
	const auto order = [](const Event& event) { return std::tuple(end_of(event), event.fields.starts_at, event.id); };
	std::optional<Event> found;
	for (const auto& event : events) {
		const bool applies = project && std::string_view(event_phase(event, now)) == "open" && contains(event.fields.projects, project->code) && contains(event.fields.channels, platform);
		if (!applies || (wanted && event.id != *wanted)) continue;
		if (!found || order(event) < order(*found)) found = event;
	}
	if (wanted && !found) throw BountyError("event_not_applicable");
	return found;
}

EventFields check_draft(const EventDraft& draft, const std::optional<Event>& current, const std::vector<std::string>& registered, std::int64_t now) {
	const auto refuse_if = [](bool wrong, const char* code) {
		if (wrong) throw BountyError(code);
	};
	refuse_if(current && std::string_view(event_phase(*current, now)) == "ended", "event_ended");
	auto out = current ? current->fields : EventFields{};
	out.title = js_trim(draft.title.value_or(out.title));
	refuse_if(out.title.empty() || js_length(out.title) > kMaxEventTitle || !is_one_line(out.title), "title_invalid");
	out.guidance = js_trim(draft.guidance.value_or(out.guidance));
	refuse_if(js_length(out.guidance) > kMaxEventGuidance || !is_one_line(out.guidance), "guidance_invalid");
	out.starts_at = draft.starts_at.value_or(out.starts_at);
	out.ends_at = draft.ends_at.value_or(out.ends_at);
	refuse_if(out.starts_at <= 0 || out.ends_at <= 0 || out.starts_at >= out.ends_at, "period_invalid");
	out.projects = clean_codes(draft.projects.value_or(out.projects));
	refuse_if(out.projects.empty() || out.projects.size() > kMaxEventProjects, "projects_invalid");
	refuse_if(!std::all_of(out.projects.begin(), out.projects.end(), [&](const std::string& code) { return contains(registered, code); }), "unknown_project");
	const auto wanted = draft.channels.value_or(out.channels);
	refuse_if(!std::all_of(wanted.begin(), wanted.end(), [](const std::string& channel) { return contains(event_channels(), channel); }), "channels_invalid");
	out.channels.clear();
	std::copy_if(event_channels().begin(), event_channels().end(), std::back_inserter(out.channels), [&](const std::string& channel) { return contains(wanted, channel); });
	refuse_if(out.channels.empty(), "channels_invalid");
	if (!current || current->fields.starts_at > now) return out;
	//始まった企画は開始を動かさず、対象を減らさない
	refuse_if(out.starts_at != current->fields.starts_at, "event_started");
	const auto& before = current->fields.projects;
	refuse_if(!std::all_of(before.begin(), before.end(), [&](const std::string& code) { return contains(out.projects, code); }), "event_projects_reduced");
	return out;
}

std::vector<std::string> EventService::registered() const {
	std::vector<std::string> out;
	for (const auto& project : projects_()) out.push_back(project.code);
	return out;
}

Event EventService::existing(const std::string& id) {
	auto event = store_.event(id);
	if (!event) throw BountyError("event_not_found");
	return std::move(*event);
}

std::vector<Json> EventService::list() {
	std::vector<Json> out;
	for (const auto& event : store_.events()) out.push_back(body_of(event, store_.now()));
	return out;
}

Json EventService::create(const EventDraft& draft, const std::string& actor) {
	const auto now = store_.now();
	return body_of(store_.create_event(check_draft(draft, std::nullopt, registered(), now), actor, now), now);
}

Json EventService::update(const std::string& id, const EventDraft& draft) {
	const auto current = existing(id);
	const auto now = store_.now();
	if (!store_.update_event(current, check_draft(draft, current, registered(), now), now)) throw BountyError("state_changed");
	return body_of(existing(id), now);
}

Json EventService::end_early(const std::string& id, const std::string& actor) {
	const auto current = existing(id);
	const auto now = store_.now();
	if (std::string_view(event_phase(current, now)) == "ended") throw BountyError("event_ended");
	if (!store_.end_event(id, actor, now)) throw BountyError("state_changed");
	return body_of(existing(id), now);
}

} // namespace concordia::bounty
