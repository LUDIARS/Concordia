#include "agent_instructions/policy.hpp"

#include "desk/policy.hpp"
#include "shared/iso_time.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace concordia::agent_instructions {

namespace {

bool one_of(std::string_view value, std::initializer_list<std::string_view> allowed) {
	return std::find(allowed.begin(), allowed.end(), value) != allowed.end();
}

bool is_hex6(std::string_view text) {
	if (text.size() != 6) return false;
	return std::all_of(text.begin(), text.end(), [](char c) {
		return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
	});
}

} // namespace

bool is_instruction_agent(std::string_view value) {
	return one_of(value, {"dots", "duet", "muse", "grok", "gemini"});
}

bool is_instruction_type(std::string_view value) {
	return one_of(value, {"notify_only", "run_task", "status_query", "playtest", "card_triage"});
}

bool is_instruction_status(std::string_view value) {
	return one_of(value, {"pending", "acked", "done", "failed"});
}

std::string iso_seconds(std::int64_t epoch_ms) {
	//format_iso_ms は "YYYY-MM-DDTHH:MM:SS.sssZ"。秒精度に落とす (TS 版 isoSeconds)
	return shared::format_iso_ms(epoch_ms).substr(0, 19) + "Z";
}

std::string new_instruction_id(std::string_view agent, std::int64_t epoch_ms, std::string_view suffix_hex) {
	std::string stamp;
	for (const char c : iso_seconds(epoch_ms)) {
		if (c != '-' && c != ':') stamp += c;
	}
	return "inst:" + std::string(agent) + ":" + stamp + ":" + std::string(suffix_hex);
}

bool is_instruction_id(std::string_view id) {
	//^inst:[a-z][a-z0-9_-]{0,31}:\d{8}T\d{6}Z:[0-9a-f]{6}$
	if (id.substr(0, 5) != "inst:") return false;
	const auto rest = id.substr(5);
	const auto colon = rest.find(':');
	if (colon == std::string_view::npos || colon == 0 || colon > 32) return false;
	const auto agent = rest.substr(0, colon);
	if (agent.front() < 'a' || agent.front() > 'z') return false;
	for (const char c : agent) {
		const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
		if (!ok) return false;
	}
	const auto tail = rest.substr(colon + 1);
	//YYYYMMDDTHHMMSSZ:hex6 = 16 + 1 + 6
	if (tail.size() != 23 || tail[8] != 'T' || tail[15] != 'Z' || tail[16] != ':') return false;
	for (std::size_t i = 0; i < 15; ++i) {
		if (i == 8) continue;
		if (tail[i] < '0' || tail[i] > '9') return false;
	}
	return is_hex6(tail.substr(17));
}

ParamsWithDedupeKey with_dedupe_key(lapilli::Json params, const std::string& issued_key) {
	if (params.is_object()) {
		const auto it = params.find("dedupe_key");
		if (it != params.end() && it->is_string()) {
			const auto given = it->get<std::string>();
			if (!desk::js_trim_all(given).empty()) return {std::move(params), given};
		}
	} else {
		params = lapilli::Json::object();
	}
	params["dedupe_key"] = issued_key;
	return {std::move(params), issued_key};
}

std::string canonical_json(const lapilli::Json& value) {
	if (value.is_array()) {
		std::string out = "[";
		bool first = true;
		for (const auto& item : value) {
			if (!first) out += ",";
			first = false;
			out += canonical_json(item);
		}
		return out + "]";
	}
	if (value.is_object()) {
		std::vector<std::pair<std::string, const lapilli::Json*>> entries;
		for (auto it = value.begin(); it != value.end(); ++it) entries.emplace_back(it.key(), &it.value());
		std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
		std::string out = "{";
		bool first = true;
		for (const auto& [key, item] : entries) {
			if (!first) out += ",";
			first = false;
			out += lapilli::json::stringify(lapilli::Json(key));
			out += ":";
			out += canonical_json(*item);
		}
		return out + "}";
	}
	return lapilli::json::stringify(value);
}

std::string stored_summary(std::string_view summary) {
	return desk::code_point_slice(summary, kStoredSummaryMaxChars);
}

AckDecision decide_ack(std::string_view status) {
	if (status == "pending") return AckDecision::accept;
	if (status == "acked") return AckDecision::duplicate;
	return AckDecision::conflict;
}

ResultDecision decide_result(std::string_view current_status, const std::optional<std::string>& current_summary,
	const std::optional<std::string>& current_detail, std::string_view incoming_status, const std::string& incoming_summary,
	const std::optional<std::string>& incoming_detail) {
	if (current_status == "pending" || current_status == "acked") return ResultDecision::accept;
	const bool same = current_status == incoming_status && current_summary == std::optional<std::string>(incoming_summary) &&
		current_detail == incoming_detail;
	return same ? ResultDecision::duplicate : ResultDecision::conflict;
}

std::string redelivery_cutoff(std::int64_t now_ms) {
	return iso_seconds(now_ms - kAckRedeliveryMs);
}

} // namespace concordia::agent_instructions
