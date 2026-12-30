// Domain: auto-loop
#include "auto_loop/report.hpp"

#include <array>
#include <set>
#include <utility>

namespace concordia::auto_loop {

namespace body = nexus::body;
using lapilli::json::Json;

namespace {

constexpr std::size_t kMaxReport = 256 * 1024;
constexpr std::size_t kMaxSmall = 16 * 1024;
constexpr std::size_t kMaxProjects = 500;
constexpr std::size_t kMaxCategories = 200;
constexpr std::size_t kMaxClaims = 200;
constexpr std::size_t kMaxResults = 100;
constexpr std::int64_t kMaxCount = 1'000'000;
constexpr std::string_view kActio = "actio:";

constexpr std::array kOutcomes = {Outcome::Completed, Outcome::AlreadyDone, Outcome::Failed, Outcome::TimedOut, Outcome::Returned};

const Json& object_at(const Json& value, const std::string& path, const char* key) {
	const auto it = value.find(key);
	if (it == value.end()) body::fail(path + "." + key + ": required");
	return *it;
}

LoopCounts read_counts(const Json& parent, const std::string& parent_path, const char* key) {
	const auto& value = object_at(parent, parent_path, key);
	const auto path = parent_path + "." + key;
	body::strict(value, path, {"waiting", "processing", "humanReply", "implementedReview", "failed", "timedOut"});
	const auto read = [&](const char* name) { return body::count(value, path, name, kMaxCount); };
	return {read("waiting"), read("processing"), read("humanReply"), read("implementedReview"), read("failed"), read("timedOut")};
}

std::string one_line(const Json& value, const std::string& path, const char* key, std::size_t max) {
	auto text = body::text(value, path, key, 1, max);
	if (text.find_first_of("\n\t") != std::string::npos) body::fail(path + "." + key + ": must be one line");
	return text;
}

//key は名前の欄。プロジェクトはコード、カテゴリはラベル
std::vector<ScopeLine> read_lines(const Json& root, const std::string& top, const char* list, const char* key, std::size_t max) {
	std::vector<ScopeLine> out;
	std::set<std::string> seen;
	const auto& rows = body::array(root, top, list, max);
	const bool code = std::string_view(key) == "code";
	for (std::size_t i = 0; i < rows.size(); ++i) {
		const auto path = top + "." + list + "[" + std::to_string(i) + "]";
		body::strict(rows[i], path, {key, "enabled", "counts"});
		ScopeLine line;
		line.name = code ? body::token(rows[i], path, key, 64) : one_line(rows[i], path, key, 200);
		if (!seen.insert(line.name).second) body::fail(path + "." + key + ": duplicated");
		line.enabled = body::boolean(rows[i], path, "enabled");
		line.counts = read_counts(rows[i], path, "counts");
		out.push_back(std::move(line));
	}
	return out;
}

//文字列の一覧。どれも決まった文字だけの名前
std::vector<std::string> read_tokens(const Json& root, const std::string& top, const char* list, std::size_t max) {
	std::vector<std::string> out;
	std::set<std::string> seen;
	const auto& rows = body::array(root, top, list, max);
	for (std::size_t i = 0; i < rows.size(); ++i) {
		const auto index = std::to_string(i);
		//1 つの値の検査を、名前の欄と同じ道で行う
		const Json wrapped{{index, rows[i]}};
		auto text = body::token(wrapped, top + "." + list, index.c_str(), 200);
		if (!seen.insert(text).second) body::fail(top + "." + list + "." + index + ": duplicated");
		out.push_back(std::move(text));
	}
	return out;
}

LoopReport read_report(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "switchedOn", "running", "stampede", "scope", "stopReasons", "projects", "categories", "totals", "slots", "tasksState", "claims"});
	body::schema_version(root, top);
	LoopReport out;
	out.switched_on = body::boolean(root, top, "switchedOn");
	out.running = body::boolean(root, top, "running");
	out.stampede = body::boolean(root, top, "stampede");
	out.scope = body::one_of(root, top, "scope", {"all-enabled", "owner-personal-only"});
	out.stop_reasons = read_tokens(root, top, "stopReasons", 20);
	//動いているのに理由がある・切なのに動いている、という食い違いは、どちらを信じるか決められないので断る
	if (out.running && (!out.switched_on || !out.stop_reasons.empty())) body::fail("body.running: must be false while the switch is off or a stop reason is given");
	out.projects = read_lines(root, top, "projects", "code", kMaxProjects);
	out.categories = read_lines(root, top, "categories", "label", kMaxCategories);
	out.totals = read_counts(root, top, "totals");
	const auto& slots = object_at(root, top, "slots");
	body::strict(slots, "body.slots", {"used", "limit"});
	out.slots_used = body::count(slots, "body.slots", "used", 1000);
	out.slots_limit = body::count(slots, "body.slots", "limit", 1000);
	out.tasks_state = body::one_of(root, top, "tasksState", {"loading", "ready", "stale"});
	out.claims = read_tokens(root, top, "claims", kMaxClaims);
	return out;
}

ClaimRequest read_claim(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "claimId", "reference", "code", "taskVersion", "check"});
	body::schema_version(root, top);
	ClaimRequest out;
	out.claim_id = body::token(root, top, "claimId", 200);
	out.reference = body::token(root, top, "reference", 200);
	if (!out.reference.starts_with(kActio) || out.reference.size() == kActio.size()) body::fail("body.reference: must be an Actio reference");
	out.project = body::token(root, top, "code", 64);
	out.task_version = body::token(root, top, "taskVersion", 64);
	const auto& check = object_at(root, top, "check");
	const std::string path = "body.check";
	body::strict(check, path, {"rulesVersion", "result", "cardId"});
	if (body::count(check, path, "rulesVersion", 1000) < kCheckRulesVersion) body::fail("body.check.rulesVersion: too old");
	const bool approved = body::one_of(check, path, "result", {"clear", "approved"}) == "approved";
	if (approved) out.card_id = body::token(check, path, "cardId", 200);
	else if (check.contains("cardId")) body::fail("body.check.cardId: only with approved");
	return out;
}

std::vector<ClaimResult> read_results(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "results"});
	body::schema_version(root, top);
	std::vector<ClaimResult> out;
	std::set<std::string> seen;
	const auto& rows = body::array(root, top, "results", kMaxResults);
	for (std::size_t i = 0; i < rows.size(); ++i) {
		const auto path = "body.results[" + std::to_string(i) + "]";
		body::strict(rows[i], path, {"claimId", "outcome"});
		ClaimResult row;
		row.claim_id = body::token(rows[i], path, "claimId", 200);
		if (!seen.insert(row.claim_id).second) body::fail(path + ".claimId: duplicated");
		const auto name = body::one_of(rows[i], path, "outcome", {"completed", "already_done", "failed", "timed_out", "returned"});
		for (const auto outcome : kOutcomes) {
			if (name_of(outcome) == name) row.outcome = outcome;
		}
		out.push_back(std::move(row));
	}
	return out;
}

template <class T, class Read>
nexus::Parsed<T> parse(std::string_view text, std::size_t max, Read&& read) {
	try {
		return {read(body::parse(text, max)), {}};
	} catch (const body::Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}

} // namespace

Json LoopCounts::to_json() const {
	return Json{{"waiting", waiting}, {"processing", processing}, {"humanReply", human_reply}, {"implementedReview", implemented_review}, {"failed", failed}, {"timedOut", timed_out}};
}

std::string_view name_of(Outcome value) {
	switch (value) {
	case Outcome::Completed: return "completed";
	case Outcome::AlreadyDone: return "already_done";
	case Outcome::Failed: return "failed";
	case Outcome::TimedOut: return "timed_out";
	case Outcome::Returned: return "returned";
	}
	return "failed";
}

nexus::Parsed<LoopReport> parse_loop_report(std::string_view text) { return parse<LoopReport>(text, kMaxReport, read_report); }
nexus::Parsed<ClaimRequest> parse_claim(std::string_view text) { return parse<ClaimRequest>(text, kMaxSmall, read_claim); }
nexus::Parsed<std::vector<ClaimResult>> parse_results(std::string_view text) { return parse<std::vector<ClaimResult>>(text, kMaxSmall * 4, read_results); }

} // namespace concordia::auto_loop
