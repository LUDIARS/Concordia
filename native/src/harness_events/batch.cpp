// Domain: execution-worker
// @implements SPEC-CC-WORKER-HARNESS
#include "harness_events/batch.hpp"

#include "nexus/secret_shapes.hpp"

#include <algorithm>
#include <cstdint>
#include <set>

namespace concordia::harness_events {

namespace body = nexus::body;

namespace {

constexpr std::int64_t kMaxNumber = 9'007'199'254'740'991;
constexpr std::size_t kMaxId = 128;
constexpr std::size_t kMaxSummary = 512;

Json id_or_null(const Json& object, const std::string& path, const char* key) {
	if (object.contains(key) && object.at(key).is_null()) return nullptr;
	return body::token(object, path, key, kMaxId);
}
std::int64_t positive(const Json& object, const std::string& path, const char* key) {
	const auto out = body::count(object, path, key, kMaxNumber);
	if (out == 0) body::fail(path + "." + key + ": must be at least 1");
	return out;
}
//決まった文だけのはずの所。鍵の形と改行を断る
std::string summary(const Json& object, const std::string& path) {
	auto out = body::text(object, path, "summary", 1, kMaxSummary);
	if (std::ranges::any_of(out, [](unsigned char c) { return c < 0x20 || c == 0x7f; })) body::fail(path + ".summary: control characters are not allowed");
	if (nexus::find_secret_shape(out)) body::fail(path + ".summary: looks like a secret");
	return out;
}

//1 件を、だれの・どの試行の物かの欄を除いて読む
Json read_event(const Json& event, const std::string& path) {
	body::strict(event, path, {"eventId", "evaluationId", "ruleId", "sequence", "observedAt", "severity", "decision", "summary", "evidenceRef"});
	Json out{{"eventId", body::token(event, path, "eventId", kMaxId)}, {"evaluationId", body::token(event, path, "evaluationId", kMaxId)}, {"ruleId", id_or_null(event, path, "ruleId")},
		{"sequence", positive(event, path, "sequence")}, {"observedAt", body::iso_time(event, path, "observedAt")}, {"severity", body::one_of(event, path, "severity", {"info", "warning", "error"})},
		{"decision", body::one_of(event, path, "decision", {"allow", "warn", "deny"})}, {"summary", summary(event, path)}, {"evidenceRef", id_or_null(event, path, "evidenceRef")}};
	//規則の無い記録は、許した時だけ
	if (out.at("ruleId").is_null() && out.at("decision") != Json("allow")) body::fail(path + ".ruleId: required unless allowed");
	return out;
}

Json read_events(const Json& root, const std::string& top) {
	Json out = Json::array();
	std::set<std::string> ids;
	for (const auto& event : body::array(root, top, "events", kMaxEvents)) {
		const auto path = top + ".events[" + std::to_string(out.size()) + "]";
		auto one = read_event(event, path);
		if (!out.empty() && one.at("sequence").get<std::int64_t>() != out.back().at("sequence").get<std::int64_t>() + 1) body::fail(path + ".sequence: must follow the one before");
		if (!ids.insert(one.at("eventId").get<std::string>()).second) body::fail(path + ".eventId: used twice");
		out.push_back(std::move(one));
	}
	if (out.empty()) body::fail(top + ".events: must not be empty");
	return out;
}

Batch read_batch(const Json& root) {
	const std::string top = "body";
	Batch out;
	out.kind = body::one_of(root, top, "kind", {"events", "gap", "close"});
	if (out.kind == "events") body::strict(root, top, {"schemaVersion", "kind", "orgId", "environmentId", "workerId", "workflowRunId", "nodeId", "attempt", "events"});
	else if (out.kind == "gap") body::strict(root, top, {"schemaVersion", "kind", "orgId", "environmentId", "workerId", "workflowRunId", "nodeId", "attempt", "from", "to", "reason"});
	else body::strict(root, top, {"schemaVersion", "kind", "orgId", "environmentId", "workerId", "workflowRunId", "nodeId", "attempt", "lastSequence"});
	body::schema_version(root, top);
	out.worker_id = body::token(root, top, "workerId", kMaxId);
	out.body = Json{{"schemaVersion", 1}, {"kind", out.kind}, {"orgId", body::token(root, top, "orgId", kMaxId)}, {"environmentId", body::token(root, top, "environmentId", kMaxId)}, {"workerId", out.worker_id},
		{"workflowRunId", body::token(root, top, "workflowRunId", kMaxId)}, {"nodeId", body::token(root, top, "nodeId", kMaxId)}, {"attempt", positive(root, top, "attempt")}};
	if (out.kind == "events") {
		out.body["events"] = read_events(root, top);
	} else if (out.kind == "gap") {
		const auto from = positive(root, top, "from");
		const auto to = positive(root, top, "to");
		if (to < from) body::fail("body.to: must not be before from");
		out.body["from"] = from;
		out.body["to"] = to;
		out.body["reason"] = body::token(root, top, "reason", 64);
	} else {
		out.body["lastSequence"] = body::count(root, top, "lastSequence", kMaxNumber);
	}
	return out;
}

} // namespace

nexus::Parsed<Batch> parse_batch(std::string_view text) {
	try {
		return {read_batch(body::parse(text, kMaxBatch)), {}};
	} catch (const body::Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}

} // namespace concordia::harness_events
