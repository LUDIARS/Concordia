// Domain: state-mirror
// @spec 子から受けた状態の写し
#include "state_mirror/envelope.hpp"

#include "nexus/secret_shapes.hpp"

#include <utility>

namespace concordia::state_mirror {

namespace body = nexus::body;

namespace {

constexpr std::int64_t kMaxNumber = 9'007'199'254'740'991;
constexpr std::size_t kMaxTests = 200;
constexpr const char* kLocalPr = "local-pr/";

//鍵の形をした文は、子が伏せて送る。伏せていなければ受けない
std::string plain(const Json& object, const std::string& path, const char* key, std::size_t max) {
	auto out = body::text(object, path, key, 1, max);
	if (nexus::find_secret_shape(out)) body::fail(path + "." + key + ": looks like a secret");
	return out;
}
bool is_null(const Json& object, const char* key) { return object.contains(key) && object.at(key).is_null(); }
//null を「分からない」として書かせる欄。書き忘れは断る
Json nullable_token(const Json& object, const std::string& path, const char* key, std::size_t max) {
	return is_null(object, key) ? Json(nullptr) : Json(body::token(object, path, key, max));
}
const Json& member(const Json& object, const std::string& path, const char* key) {
	if (!object.contains(key)) body::fail(path + "." + key + ": required");
	return object.at(key);
}
Json tokens(const Json& object, const std::string& path, const char* key, std::size_t max) {
	Json out = Json::array();
	for (const auto& each : body::array(object, path, key, max)) out.push_back(body::token(Json{{"name", each}}, path + "." + key, "name", 64));
	return out;
}

Json read_decision(const Json& decision, const std::string& path) {
	body::strict(decision, path, {"state", "riskScore", "riskThreshold"});
	//点は小数のことがあるので、10 進の文字列で運ぶ
	return Json{{"state", body::token(decision, path, "state", 40)}, {"riskScore", nullable_token(decision, path, "riskScore", 24)}, {"riskThreshold", nullable_token(decision, path, "riskThreshold", 24)}};
}
Json read_tests(const Json& object, const std::string& path) {
	Json out = Json::array();
	for (const auto& test : body::array(object, path, "tests", kMaxTests)) {
		const auto at = path + ".tests[" + std::to_string(out.size()) + "]";
		body::strict(test, at, {"name", "status", "durationMs"});
		const auto duration = body::optional_count(test, at, "durationMs", kMaxNumber);
		out.push_back(Json{{"name", plain(test, at, "name", 400)}, {"status", body::token(test, at, "status", 40)}, {"durationMs", duration ? Json(*duration) : Json(nullptr)}});
	}
	return out;
}
Json read_basis(const Json& basis, const std::string& path) {
	if (basis.is_null()) return nullptr;
	body::strict(basis, path, {"attemptId", "headSha", "reviewPolicyVersion", "testDefinitionVersion", "reusedStages"});
	return Json{{"attemptId", nullable_token(basis, path, "attemptId", 100)}, {"headSha", nullable_token(basis, path, "headSha", 64)},
		{"reviewPolicyVersion", nullable_token(basis, path, "reviewPolicyVersion", 64)}, {"testDefinitionVersion", nullable_token(basis, path, "testDefinitionVersion", 64)},
		{"reusedStages", tokens(basis, path, "reusedStages", 16)}};
}
Json read_in_force(const Json& basis, const std::string& path) {
	body::strict(basis, path, {"reviewPolicyVersion", "decisionPolicyVersion", "testDefinitionVersion"});
	return Json{{"reviewPolicyVersion", nullable_token(basis, path, "reviewPolicyVersion", 64)}, {"decisionPolicyVersion", nullable_token(basis, path, "decisionPolicyVersion", 64)},
		{"testDefinitionVersion", nullable_token(basis, path, "testDefinitionVersion", 64)}};
}

//差分・審査の本文・テストの出力・作業フォルダは、欄が無いので通らない
Json read_local_pr(const Json& value, const std::string& path) {
	body::strict(value, path, {"repository", "number", "title", "status", "checkStatus", "headSha", "baseRef", "reviewedHeadSha", "attemptId", "stages", "tests", "decision", "reasonCount",
								  "advisoryCount", "reviewBasis", "basisInForce"});
	Json out;
	out["repository"] = body::token(value, path, "repository", 200);
	out["number"] = body::count(value, path, "number", kMaxNumber);
	out["title"] = is_null(value, "title") ? Json(nullptr) : Json(plain(value, path, "title", 1024));
	out["status"] = body::one_of(value, path, "status", {"open", "merged", "closed"});
	out["checkStatus"] = body::one_of(value, path, "checkStatus", {"queued", "running", "test_ok", "action_required", "failed"});
	out["headSha"] = nullable_token(value, path, "headSha", 64);
	out["baseRef"] = is_null(value, "baseRef") ? Json(nullptr) : Json(plain(value, path, "baseRef", 200));
	out["reviewedHeadSha"] = nullable_token(value, path, "reviewedHeadSha", 64);
	out["attemptId"] = nullable_token(value, path, "attemptId", 100);
	out["stages"] = tokens(value, path, "stages", 16);
	out["tests"] = read_tests(value, path);
	out["decision"] = read_decision(member(value, path, "decision"), path + ".decision");
	out["reasonCount"] = body::count(value, path, "reasonCount", kMaxNumber);
	out["advisoryCount"] = body::count(value, path, "advisoryCount", kMaxNumber);
	out["reviewBasis"] = read_basis(member(value, path, "reviewBasis"), path + ".reviewBasis");
	out["basisInForce"] = read_in_force(member(value, path, "basisInForce"), path + ".basisInForce");
	return out;
}

Item read_item(const Json& value, const std::string& path) {
	body::strict(value, path, {"subject", "subjectVersion", "revision", "removed", "body"});
	Item out;
	out.subject = body::token(value, path, "subject", 200);
	if (!out.subject.starts_with(kLocalPr) || out.subject.size() == std::string_view(kLocalPr).size()) body::fail(path + ".subject: unexpected value");
	out.subject_version = body::optional_token(value, path, "subjectVersion", 64);
	out.revision = body::iso_time(value, path, "revision");
	out.removed = value.contains("removed") && body::boolean(value, path, "removed");
	if (out.removed == value.contains("body")) body::fail(path + ".body: required unless removed");
	if (!out.removed) out.body = read_local_pr(value.at("body"), path + ".body");
	return out;
}

Envelope read_envelope(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "environmentId", "workerId", "generation", "source", "epoch", "sequence", "kind", "observedAt", "items", "part", "last", "unreadable"});
	body::schema_version(root, top);
	Envelope out;
	out.environment_id = body::token(root, top, "environmentId", 64);
	out.worker_id = body::token(root, top, "workerId", 64);
	out.generation = body::count(root, top, "generation", kMaxNumber);
	//今、項目を決めてある出どころは 1 つだけ
	out.source = body::one_of(root, top, "source", {kRevisorSource});
	out.epoch = body::token(root, top, "epoch", 64);
	out.sequence = body::count(root, top, "sequence", kMaxNumber);
	if (out.sequence == 0) body::fail("body.sequence: must be at least 1");
	(void)body::iso_time(root, top, "observedAt", &out.observed_at);
	const auto kind = body::one_of(root, top, "kind", {"snapshot", "change", "confirmed"});
	out.kind = kind == "snapshot" ? EnvelopeKind::Snapshot : kind == "change" ? EnvelopeKind::Change : EnvelopeKind::Confirmed;
	if ((out.kind == EnvelopeKind::Confirmed) == root.contains("items")) body::fail("body.items: required unless confirmed");
	if ((out.kind == EnvelopeKind::Snapshot) != (root.contains("part") && root.contains("last"))) body::fail("body.part: only with snapshot");
	if (out.kind == EnvelopeKind::Snapshot) {
		out.part = body::count(root, top, "part", kMaxNumber);
		if (out.part == 0) body::fail("body.part: must be at least 1");
		out.last = body::boolean(root, top, "last");
	}
	out.unreadable = body::optional_count(root, top, "unreadable", kMaxNumber).value_or(0);
	if (out.kind == EnvelopeKind::Confirmed) return out;
	for (const auto& item : body::array(root, top, "items", kMaxItems)) {
		out.items.push_back(read_item(item, "body.items[" + std::to_string(out.items.size()) + "]"));
		if (out.kind == EnvelopeKind::Snapshot && out.items.back().removed) body::fail("body.items: a snapshot has no removed item");
	}
	return out;
}

} // namespace

nexus::Parsed<Envelope> parse_envelope(std::string_view text) {
	try {
		return {read_envelope(body::parse(text, kMaxEnvelope)), {}};
	} catch (const body::Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}

std::string item_error(const Json& item) {
	try {
		(void)read_item(item, "item");
		return {};
	} catch (const body::Invalid& invalid) {
		return invalid.message;
	}
}

} // namespace concordia::state_mirror
