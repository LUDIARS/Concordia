#include "nexus/intake.hpp"

#include "federation/protocol.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <set>
#include <stdexcept>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr std::size_t kMaxBody = 64 * 1024;
constexpr std::size_t kMaxObservations = 200;
constexpr std::size_t kMaxCards = 100;
constexpr std::size_t kMaxTaskKeys = 3;

struct Invalid {
	std::string message;
};

[[noreturn]] void fail(const std::string& message) { throw Invalid{message}; }

void strict(const Json& object, const std::string& path, std::initializer_list<std::string_view> keys) {
	if (!object.is_object()) fail(path + ": expected object");
	for (const auto& [key, value] : object.items()) {
		if (std::find(keys.begin(), keys.end(), key) == keys.end()) fail(path + "." + key + ": unknown key");
	}
}

//文字列 (UTF-8 のバイト数で min..max、制御文字なし)
std::string text(const Json& object, const std::string& path, const char* key, std::size_t min, std::size_t max) {
	const auto it = object.find(key);
	if (it == object.end()) fail(path + "." + key + ": required");
	if (!it->is_string()) fail(path + "." + key + ": expected string");
	auto value = it->get<std::string>();
	if (value.size() < min || value.size() > max) fail(path + "." + key + ": length must be " + std::to_string(min) + ".." + std::to_string(max));
	for (const unsigned char c : value) {
		if (c < 0x20 && c != '\n' && c != '\t') fail(path + "." + key + ": control characters are not allowed");
	}
	return value;
}

std::optional<std::string> optional_text(const Json& object, const std::string& path, const char* key, std::size_t min, std::size_t max) {
	if (!object.contains(key)) return std::nullopt;
	return text(object, path, key, min, max);
}

std::string one_of(const Json& object, const std::string& path, const char* key, std::initializer_list<std::string_view> values) {
	auto value = text(object, path, key, 1, 40);
	if (std::find(values.begin(), values.end(), value) == values.end()) fail(path + "." + key + ": unexpected value");
	return value;
}

std::string iso_time(const Json& object, const std::string& path, const char* key, std::int64_t* ms = nullptr) {
	auto value = text(object, path, key, 1, 40);
	const auto parsed = shared::parse_iso_ms(value);
	if (!parsed) fail(path + "." + key + ": expected ISO 8601 time with offset");
	if (ms) *ms = *parsed;
	return value;
}

bool boolean(const Json& object, const std::string& path, const char* key) {
	const auto it = object.find(key);
	if (it == object.end()) fail(path + "." + key + ": required");
	if (!it->is_boolean()) fail(path + "." + key + ": expected boolean");
	return it->get<bool>();
}

const std::string kBodyPath = "body";

const Json& array(const Json& object, const std::string& path, const char* key, std::size_t max) {
	const auto it = object.find(key);
	if (it == object.end()) fail(path + "." + key + ": required");
	if (!it->is_array()) fail(path + "." + key + ": expected array");
	if (it->size() > max) fail(path + "." + key + ": at most " + std::to_string(max) + " items");
	return *it;
}

void schema_version(const Json& object, const std::string& path) {
	const auto it = object.find("schemaVersion");
	if (it == object.end()) fail(path + ".schemaVersion: required");
	if (!it->is_number_integer() || it->get<std::int64_t>() != 1) fail(path + ".schemaVersion: must be 1");
}

Json parse_body(std::string_view body) {
	if (body.size() > kMaxBody) fail("body: too large");
	auto parsed = lapilli::json::try_parse(body);
	if (!parsed) fail("body: invalid JSON");
	return std::move(*parsed);
}

Observation read_observation(const Json& value, const std::string& path) {
	strict(value, path, {"schemaVersion", "eventId", "source", "provider", "environment", "nativeSessionId", "observedAt", "revision", "state",
		"lictor", "projectKey", "taskKeys", "prUrl"});
	schema_version(value, path);
	Observation o;
	o.event_id = text(value, path, "eventId", 1, 100);
	one_of(value, path, "source", {"nexus"});
	o.provider = text(value, path, "provider", 1, 40);
	o.environment = one_of(value, path, "environment", {"pc", "cloud", "unknown"});
	o.native_session_id = text(value, path, "nativeSessionId", 1, 200);
	o.observed_at = iso_time(value, path, "observedAt");
	const auto revision = value.find("revision");
	if (revision == value.end()) fail(path + ".revision: required");
	if (!revision->is_number_integer() || revision->get<std::int64_t>() < 0) fail(path + ".revision: expected non-negative integer");
	o.revision = revision->get<std::int64_t>();
	o.state = one_of(value, path, "state", {"active", "idle", "waiting", "ended", "archived", "unknown"});
	o.lictor = value.contains("lictor") ? one_of(value, path, "lictor", {"unknown", "connected", "disconnected"}) : "unknown";
	o.project_key = optional_text(value, path, "projectKey", 1, 100);
	if (value.contains("taskKeys")) {
		const auto& keys = array(value, path, "taskKeys", kMaxTaskKeys);
		for (std::size_t i = 0; i < keys.size(); ++i) {
			if (!keys[i].is_string()) fail(path + ".taskKeys[" + std::to_string(i) + "]: expected string");
			auto key = keys[i].get<std::string>();
			if (key.empty() || key.size() > 100) fail(path + ".taskKeys[" + std::to_string(i) + "]: length must be 1..100");
			o.task_keys.push_back(std::move(key));
		}
	}
	o.pr_url = optional_text(value, path, "prUrl", 9, 500);
	if (o.pr_url && (o.pr_url->rfind("https://", 0) != 0 || o.pr_url->find_first_of(" \n\t") != std::string::npos)) {
		fail(path + ".prUrl: must be an https URL");
	}
	return o;
}

} // namespace

Parsed<ObservationReport> parse_observation_report(std::string_view body) {
	try {
		const Json root = parse_body(body);
		strict(root, "body", {"schemaVersion", "snapshot", "observations"});
		schema_version(root, "body");
		ObservationReport report;
		const auto snapshot = root.find("snapshot");
		if (snapshot == root.end()) fail("body.snapshot: required");
		strict(*snapshot, "body.snapshot", {"snapshotId", "complete", "observedAt"});
		report.snapshot_id = text(*snapshot, "body.snapshot", "snapshotId", 1, 100);
		report.complete = boolean(*snapshot, "body.snapshot", "complete");
		report.observed_at = iso_time(*snapshot, "body.snapshot", "observedAt");
		const Json& items = array(root, kBodyPath, "observations", kMaxObservations);
		std::set<std::string> seen;
		for (std::size_t i = 0; i < items.size(); ++i) {
			auto o = read_observation(items[i], "body.observations[" + std::to_string(i) + "]");
			if (!seen.insert(o.native_session_id).second) fail("body.observations[" + std::to_string(i) + "].nativeSessionId: duplicated");
			report.observations.push_back(std::move(o));
		}
		return {std::move(report), {}};
	} catch (const Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}

Parsed<CardReport> parse_card_report(std::string_view body) {
	try {
		const Json root = parse_body(body);
		strict(root, "body", {"schemaVersion", "complete", "cards"});
		schema_version(root, "body");
		CardReport report;
		report.complete = boolean(root, "body", "complete");
		const Json& items = array(root, kBodyPath, "cards", kMaxCards);
		std::set<std::string> seen;
		for (std::size_t i = 0; i < items.size(); ++i) {
			const std::string path = "body.cards[" + std::to_string(i) + "]";
			const Json& value = items[i];
			strict(value, path, {"cardId", "runId", "kind", "summary", "humanAction", "projectKey", "raisedAt"});
			NexusCard card;
			card.card_id = text(value, path, "cardId", 1, 100);
			if (!seen.insert(card.card_id).second) fail(path + ".cardId: duplicated");
			card.run_id = text(value, path, "runId", 1, 200);
			card.kind = one_of(value, path, "kind", {"human_judgment", "human_action"}) == "human_action" ? control_cards::CardKind::human_action
																							 : control_cards::CardKind::human_judgment;
			card.summary = shared::clip_text(text(value, path, "summary", 1, 4000), control_cards::kSummaryMaxChars);
			card.human_action = optional_text(value, path, "humanAction", 1, 2000);
			card.project_key = optional_text(value, path, "projectKey", 1, 100);
			iso_time(value, path, "raisedAt", &card.raised_at_ms);
			report.cards.push_back(std::move(card));
		}
		return {std::move(report), {}};
	} catch (const Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}

ObservationStore::ApplyResult ObservationStore::apply(const std::string& site_id, const ObservationReport& report, std::int64_t now_ms) {
	std::lock_guard lock(mutex_);
	auto& site = sites_[site_id];
	ApplyResult result;
	std::set<std::string> listed;
	for (const auto& observation : report.observations) {
		listed.insert(observation.native_session_id);
		const auto it = site.find(observation.native_session_id);
		if (it != site.end() && observation.revision < it->second.observation.revision) {
			++result.ignored;
			continue;
		}
		site[observation.native_session_id] = Entry{observation, now_ms};
		++result.accepted;
	}
	if (report.complete) {
		for (auto it = site.begin(); it != site.end();) {
			if (listed.count(it->first) == 0) {
				it = site.erase(it);
				++result.removed;
			} else {
				++it;
			}
		}
	}
	if (site.empty()) sites_.erase(site_id);
	return result;
}

std::vector<ObservationStore::SiteView> ObservationStore::view(std::int64_t now_ms) {
	std::lock_guard lock(mutex_);
	std::vector<SiteView> out;
	for (auto site = sites_.begin(); site != sites_.end();) {
		SiteView view{site->first, {}};
		for (auto it = site->second.begin(); it != site->second.end();) {
			if (now_ms - it->second.received_at_ms > kForgetAfterMs) {
				it = site->second.erase(it);
			} else {
				view.entries.push_back(it->second);
				++it;
			}
		}
		if (site->second.empty()) {
			site = sites_.erase(site);
			continue;
		}
		out.push_back(std::move(view));
		++site;
	}
	return out;
}

void ObservationStore::forget(const std::string& site_id) {
	std::lock_guard lock(mutex_);
	sites_.erase(site_id);
}

std::map<std::string, std::string> parse_nexus_owners(std::string_view text) {
	std::map<std::string, std::string> owners;
	std::size_t at = 0;
	while (at <= text.size()) {
		const std::size_t end = std::min(text.find(',', at), text.size());
		const std::string part = lapilli::text::js_trim(text.substr(at, end - at));
		at = end + 1;
		if (part.empty()) continue;
		const auto eq = part.find('=');
		if (eq == std::string::npos) throw std::invalid_argument("CONCORDIA_NEXUS_OWNERS: expected site=user, got '" + part + "'");
		const std::string site = lapilli::text::js_trim(part.substr(0, eq));
		const std::string user = lapilli::text::js_trim(part.substr(eq + 1));
		if (!federation::is_site_id(site)) throw std::invalid_argument("CONCORDIA_NEXUS_OWNERS: invalid site id '" + site + "'");
		if (user.empty() || user.size() > 200 || user.find_first_of(" \t=") != std::string::npos) {
			throw std::invalid_argument("CONCORDIA_NEXUS_OWNERS: invalid user id for site '" + site + "'");
		}
		if (!owners.emplace(site, user).second) throw std::invalid_argument("CONCORDIA_NEXUS_OWNERS: site '" + site + "' appears twice");
	}
	return owners;
}

std::string owner_for(const std::map<std::string, std::string>& owners, const std::string& site_id) {
	const auto it = owners.find(site_id);
	return it != owners.end() ? it->second : std::string(kUnmappedOwnerPrefix) + site_id;
}

CardSyncResult sync_cards(control_cards::ControlCardRepository& repo, const std::string& site_id, const std::string& owner,
	const CardReport& report, std::int64_t now_ms, const std::function<std::string()>& new_id) {
	const std::string source_kind = std::string(kCardSourcePrefix) + site_id;
	CardSyncResult result;
	std::set<std::string> listed;
	for (const auto& card : report.cards) {
		listed.insert(card.card_id);
		control_cards::CardSourceItem item;
		item.source_kind = source_kind;
		item.source_key = card.card_id;
		item.card_kind = card.kind;
		item.summary = card.summary;
		item.human_action = card.human_action;
		item.raised_at = card.raised_at_ms;
		item.session_id = card.run_id;
		item.project = card.project_key;
		item.owner_user_id = owner;
		const auto existing = repo.find_by_source(source_kind, card.card_id);
		if (!existing || existing->state == control_cards::CardState::closed) {
			repo.open(new_id(), item, now_ms);
			++result.opened;
		} else if (existing->state == control_cards::CardState::open) {
			repo.refresh(existing->id, item, now_ms);
			++result.refreshed;
		}
		//捨てた (discarded) カードは Cc の人の判断なので、出所の報告で開け直さない
	}
	if (report.complete) {
		for (const auto& card : repo.list_open_by_kind_prefix(source_kind)) {
			if (card.source_kind != source_kind || listed.count(card.source_key) > 0) continue;
			if (repo.close(card.id, "resolved_at_source", now_ms)) ++result.closed;
		}
	}
	return result;
}

} // namespace concordia::nexus
