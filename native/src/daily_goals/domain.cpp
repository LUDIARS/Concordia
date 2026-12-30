// Domain: daily-goal-run
#include "daily_goals/domain.hpp"

#include "org/store.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <utility>

namespace concordia::daily_goals {

namespace {

using org::text_of;

constexpr std::array<std::pair<std::string_view, std::string_view>, 3> kFields = {{
	{"project", "プロジェクト"}, {"goal", "ゴール (その日に達成すること)"}, {"acceptance", "受入条件 (何がそろったら達成か)"}}};
constexpr std::array<std::pair<std::string_view, std::string_view>, 3> kVerdicts = {{{"on_track", "順調"}, {"behind", "遅れ気味"}, {"stalled", "停滞"}}};
constexpr std::array<std::pair<std::string_view, std::string_view>, 4> kOutlooks = {{{"reached", "到達"}, {"likely", "見込みあり"}, {"at_risk", "危うい"}, {"unlikely", "見込みなし"}}};

template <std::size_t N>
std::string_view label_in(const std::array<std::pair<std::string_view, std::string_view>, N>& table, std::string_view key) {
	for (const auto& [name, label] : table) {
		if (name == key) return label;
	}
	return {};
}

void put(Json& out, const char* key, const std::optional<std::string>& value) {
	if (value) out[key] = *value;
}

Json number_or_null(const std::optional<std::int64_t>& value) { return value ? Json(*value) : Json(nullptr); }

const Json& member(const Json& value, const char* key) {
	static const Json kNull = nullptr;
	if (!value.is_object()) return kNull;
	const auto it = value.find(key);
	return it == value.end() ? kNull : *it;
}

} // namespace

std::string_view field_label(std::string_view field) { return label_in(kFields, field); }
bool is_verdict(std::string_view value) { return !label_in(kVerdicts, value).empty(); }
bool is_outlook(std::string_view value) { return !label_in(kOutlooks, value).empty(); }
std::string_view verdict_label(std::string_view verdict) { return label_in(kVerdicts, verdict); }
std::string_view outlook_label(std::string_view outlook) { return label_in(kOutlooks, outlook); }

std::vector<std::string> strings_from(const Json& value) {
	std::vector<std::string> out;
	if (!value.is_array()) return out;
	for (const auto& entry : value) {
		if (entry.is_string()) out.push_back(entry.get<std::string>());
	}
	return out;
}

std::vector<std::string> distinct(const std::vector<std::string>& values) {
	std::vector<std::string> out;
	for (const auto& value : values) {
		if (std::find(out.begin(), out.end(), value) == out.end()) out.push_back(value);
	}
	return out;
}

std::vector<std::string> Goal::refs_of(const std::string& item) const {
	return progress.is_object() && progress.contains(item) ? strings_from(progress.at(item)) : std::vector<std::string>{};
}

bool Evidence::has(const std::string& key) const {
	return std::any_of(items.begin(), items.end(), [&](const EvidenceItem& item) { return item.key == key; });
}

std::string describe_permissions(const Permissions& permissions) {
	std::vector<std::string> parts;
	for (std::size_t i = 0; i < permissions.size(); ++i) parts.push_back(std::string(kPermissionLabels[i]) + "=" + (permissions[i] ? "可" : "不可"));
	return lapilli::text::js_join(parts, " / ");
}

std::string describe_tasks(const std::vector<std::string>& ids) {
	if (ids.empty()) return "なし";
	std::vector<std::string> parts;
	for (const auto& id : ids) parts.push_back("actio:" + id);
	return lapilli::text::js_join(parts, ", ");
}

Json to_json(const Permissions& value) {
	Json out = Json::object();
	for (std::size_t i = 0; i < value.size(); ++i) out[std::string(kPermissionKeys[i])] = value[i];
	return out;
}

Json to_json(const Confirmer& value) {
	Json out{{"platform", "discord"}, {"userId", value.user_id}, {"guildId", value.guild_id}, {"channelId", value.channel_id}};
	put(out, "messageId", value.message_id);
	return out;
}

Json to_json(const Goal& value) {
	Json out{{"id", value.id}, {"date", value.date}, {"project", value.project}, {"repoPath", value.repo_path}, {"goalText", value.goal_text}, {"acceptance", value.acceptance},
		{"actioTaskIds", value.task_ids}, {"permissions", to_json(value.permissions)}, {"confirmedBy", to_json(value.confirmed_by)}, {"confirmedAt", value.confirmed_at},
		{"status", value.status}, {"createdAt", value.created_at}, {"alertCount", value.alert_count}};
	put(out, "sessionId", value.session_id);
	if (value.alert_streak_since) out["alertStreakSince"] = *value.alert_streak_since;
	put(out, "stopReason", value.stop_reason);
	put(out, "stoppedBy", value.stopped_by);
	if (!value.remaining.is_null()) out["remaining"] = value.remaining;
	put(out, "sourceMessageId", value.source_message_id);
	if (!value.progress.is_null()) out["acceptanceProgress"] = value.progress;
	return out;
}

Json to_json(const Extracted& value) {
	Json out = Json::object();
	put(out, "project", value.project);
	put(out, "goalText", value.goal_text);
	out["acceptance"] = value.acceptance;
	out["permissions"] = to_json(value.permissions);
	out["actioTaskIds"] = value.task_ids;
	out["quotes"] = value.quotes;
	return out;
}

Json to_json(const Draft& value) {
	Json out{{"id", value.id}, {"businessDate", value.business_date}, {"sourceMessageId", value.source_message_id}, {"authorUserId", value.author_user_id}, {"guildId", value.guild_id},
		{"channelId", value.channel_id}, {"textParts", value.text_parts}, {"extracted", value.extracted ? to_json(*value.extracted) : Json(nullptr)}, {"missing", value.missing},
		{"status", value.status}, {"createdAt", value.created_at}, {"updatedAt", value.updated_at}};
	put(out, "threadId", value.thread_id);
	put(out, "goalId", value.goal_id);
	return out;
}

Json to_json(const Day& value) {
	Json out{{"businessDate", value.business_date}, {"reminderState", value.reminder_state}, {"closeState", value.close_state}, {"diaryState", value.diary_state},
		{"noteState", value.note_state}, {"nextAttemptAt", value.next_attempt_at}, {"updatedAt", value.updated_at}};
	put(out, "noGoalBy", value.no_goal_by);
	if (value.no_goal_at) out["noGoalAt"] = *value.no_goal_at;
	put(out, "reminderMessageId", value.reminder_message_id);
	put(out, "summaryTitle", value.summary_title);
	put(out, "summaryMarkdown", value.summary_markdown);
	put(out, "diaryUrl", value.diary_url);
	put(out, "noteId", value.note_id);
	put(out, "noteUrl", value.note_url);
	put(out, "error", value.error);
	return out;
}

Json to_json(const Evidence& value) {
	Json items = Json::array();
	for (const auto& item : value.items) items.push_back(Json{{"key", item.key}, {"kind", item.kind}, {"summary", item.summary}, {"at", number_or_null(item.at)}});
	return Json{{"items", items}, {"taskStatuses", value.task_statuses}, {"unavailable", value.unavailable}};
}

Json to_json(const Judgment& value) {
	Json rows = Json::array();
	for (const auto& entry : value.acceptance) rows.push_back(Json{{"item", entry.item}, {"outlook", entry.outlook}, {"refs", entry.refs}});
	return Json{{"verdict", value.verdict}, {"reason", value.reason}, {"acceptance", rows}};
}

Json to_json(const Checkpoint& value) {
	return Json{{"id", value.id}, {"goalId", value.goal_id}, {"at", value.at}, {"kind", value.kind}, {"evidence", to_json(value.evidence)}, {"progress", value.progress},
		{"report", org::or_null(value.report)}, {"decision", value.decision}, {"judgment", value.judgment ? to_json(*value.judgment) : Json(nullptr)}};
}

Json to_json(const TimelineEntry& value) { return Json{{"at", value.at}, {"text", value.text}}; }

Json to_json(const Card& value) {
	return Json{{"id", value.id}, {"kind", value.kind}, {"refId", value.ref_id}, {"revision", value.revision}, {"deliveredRevision", value.delivered_revision},
		{"channelId", org::or_null(value.channel_id)}, {"messageId", org::or_null(value.message_id)}, {"intent", value.intent}, {"deliveryStatus", value.delivery_status},
		{"lastError", org::or_null(value.last_error)}};
}

Json to_json(const Alert& value) {
	return Json{{"id", value.id}, {"goalId", value.goal_id}, {"at", value.at}, {"kind", value.kind}, {"verdict", value.verdict}, {"text", value.text},
		{"mentionUserId", value.mention_user_id}, {"status", value.status}, {"messageId", org::or_null(value.message_id)}, {"lastError", org::or_null(value.last_error)}};
}

Permissions permissions_from(const Json& value) {
	Permissions out{};
	for (std::size_t i = 0; i < out.size(); ++i) out[i] = member(value, std::string(kPermissionKeys[i]).c_str()) == true;
	return out;
}

Confirmer confirmer_from(const Json& value) {
	return {text_of(value, "userId").value_or(""), text_of(value, "guildId").value_or(""), text_of(value, "channelId").value_or(""), text_of(value, "messageId")};
}

Extracted extracted_from(const Json& value) {
	Extracted out;
	out.project = text_of(value, "project");
	out.goal_text = text_of(value, "goalText");
	out.acceptance = strings_from(member(value, "acceptance"));
	out.permissions = permissions_from(member(value, "permissions"));
	out.task_ids = strings_from(member(value, "actioTaskIds"));
	if (member(value, "quotes").is_object()) out.quotes = value.at("quotes");
	return out;
}

Evidence evidence_from(const Json& value) {
	Evidence out;
	if (const auto& items = member(value, "items"); items.is_array()) {
		for (const auto& item : items) {
			const auto& at = member(item, "at");
			out.items.push_back({text_of(item, "key").value_or(""), text_of(item, "kind").value_or(""), text_of(item, "summary").value_or(""),
				at.is_number() ? std::optional(at.get<std::int64_t>()) : std::nullopt});
		}
	}
	if (member(value, "taskStatuses").is_object()) out.task_statuses = value.at("taskStatuses");
	out.unavailable = strings_from(member(value, "unavailable"));
	return out;
}

Judgment judgment_from(const Json& value) {
	Judgment out{text_of(value, "verdict").value_or(""), text_of(value, "reason").value_or(""), {}};
	if (const auto& rows = member(value, "acceptance"); rows.is_array()) {
		for (const auto& row : rows) out.acceptance.push_back({text_of(row, "item").value_or(""), text_of(row, "outlook").value_or(""), strings_from(member(row, "refs"))});
	}
	return out;
}

} // namespace concordia::daily_goals
