// Domain: session-runs
// @spec クラウドのセッションで 1 回だけ動かす台帳 (C++ 版)
#include "session_runs/contract.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <array>
#include <set>

namespace concordia::session_runs {

namespace body = nexus::body;

namespace {

constexpr std::size_t kMaxFinishBody = 256 * 1024;	//答えの文 (kMaxAnswerText) を ASCII だけの JSON で書いても入る
constexpr std::size_t kMaxBody = 64 * 1024;	//長い文 (kMaxLongText) を ASCII だけの JSON で書いても、1 つは入る
constexpr std::size_t kMaxInputItems = 32;
constexpr std::size_t kMaxDescribe = 40;
constexpr std::size_t kNonceLength = 43;	//256 ビットの base64url
constexpr std::int64_t kMaxPid = 4'294'967'295;

template <class E, std::size_t N>
E value_of(const std::array<std::pair<E, std::string_view>, N>& table, const std::string& text, const std::string& path) {
	for (const auto& [value, name] : table) {
		if (name == text) return value;
	}
	body::fail(path + ": unexpected value");
}
template <class E, std::size_t N>
std::string_view name_in(const std::array<std::pair<E, std::string_view>, N>& table, E value) {
	for (const auto& [each, name] : table) {
		if (each == value) return name;
	}
	return {};
}

constexpr std::array<std::pair<Kind, std::string_view>, 2> kKinds{{{Kind::OneShot, "one-shot"}, {Kind::Service, "service"}}};
constexpr std::array<std::pair<ReceiptResult, std::string_view>, 3> kReceipts{{{ReceiptResult::Accepted, "accepted"}, {ReceiptResult::Unknown, "unknown"}, {ReceiptResult::Refused, "refused"}}};
constexpr std::array<std::pair<ProductState, std::string_view>, 4> kProducts{{
	{ProductState::Starting, "starting"}, {ProductState::Ready, "ready"}, {ProductState::Degraded, "degraded"}, {ProductState::Exited, "exited"}}};
constexpr std::array<std::pair<Outcome, std::string_view>, 3> kOutcomes{{{Outcome::Succeeded, "succeeded"}, {Outcome::Failed, "failed"}, {Outcome::Cancelled, "cancelled"}}};
constexpr std::array<std::pair<Cleanup, std::string_view>, 3> kCleanups{{{Cleanup::Clean, "clean"}, {Cleanup::Leftover, "leftover"}, {Cleanup::Unknown, "unknown"}}};

template <class E, std::size_t N>
E read_one(const std::array<std::pair<E, std::string_view>, N>& table, const Json& object, const std::string& path, const char* key) {
	return value_of(table, body::text(object, path, key, 1, 40), path + "." + key);
}

//null を「分からない」として書かせる欄。書き忘れは断る
std::optional<std::int64_t> nullable_count(const Json& object, const std::string& path, const char* key, std::int64_t max) {
	if (object.contains(key) && object.at(key).is_null()) return std::nullopt;
	return body::count(object, path, key, max);
}

//これより大きい整数は、JSON を読む側によって別の値になる
constexpr std::int64_t kMaxSafeInteger = 9'007'199'254'740'991;
bool is_safe_integer(const Json& value) {
	if (!value.is_number_integer()) return false;
	if (value.is_number_unsigned()) return value.get<std::uint64_t>() <= static_cast<std::uint64_t>(kMaxSafeInteger);
	const auto number = value.get<std::int64_t>();
	return number >= -kMaxSafeInteger && number <= kMaxSafeInteger;
}

std::map<std::string, Json> read_input(const Json& root) {
	const std::string top = "body";
	const auto& rows = fields::object(root, top, "input");
	const std::string path = "body.input";
	if (rows.size() > kMaxInputItems) body::fail(path + ": at most " + std::to_string(kMaxInputItems) + " items");
	std::map<std::string, Json> out;
	for (const auto& [key, value] : rows.items()) {
		(void)body::token(Json{{"name", key}}, path, "name", 64);
		if (value.is_string()) out.emplace(key, body::text(rows, path, key.c_str(), 0, kMaxLongText));
		else if (value.is_boolean() || is_safe_integer(value)) out.emplace(key, value);
		else body::fail(path + "." + key + ": expected string, integer or boolean");
	}
	return out;
}

Submission read_submission(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "idempotencyKey", "ledgerEpoch", "requester", "workflow", "service", "operation", "profile", "target", "input"});
	body::schema_version(root, top);
	Submission out;
	out.idempotency_key = body::token(root, top, "idempotencyKey", 200);
	out.ledger_epoch = body::token(root, top, "ledgerEpoch", 64);
	out.owner_request = body::one_of(root, top, "requester", {"owner", "other"}) == "owner";
	const auto& workflow = fields::object(root, top, "workflow");
	body::strict(workflow, "body.workflow", {"id", "version", "definitionHash"});
	out.workflow_id = body::token(workflow, "body.workflow", "id", 64);
	out.workflow_version = body::token(workflow, "body.workflow", "version", 64);
	out.definition_hash = fields::sha256(workflow, "body.workflow", "definitionHash");
	out.service = body::token(root, top, "service", 64);
	out.operation = body::token(root, top, "operation", 64);
	out.profile = body::token(root, top, "profile", 64);
	out.target = body::token(root, top, "target", 64);
	out.input = read_input(root);
	return out;
}

LaunchAsk read_launch(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "attemptId", "ledgerEpoch", "workflowVersion", "service", "operation", "profile", "target", "requestHash"});
	body::schema_version(root, top);
	return {body::token(root, top, "attemptId", 200), body::token(root, top, "ledgerEpoch", 64), body::token(root, top, "workflowVersion", 64),
		body::token(root, top, "service", 64), body::token(root, top, "operation", 64), body::token(root, top, "profile", 64), body::token(root, top, "target", 64),
		fields::sha256(root, top, "requestHash")};
}

Receipt read_receipt(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "attemptId", "result", "remoteId", "reason", "blockedUntil"});
	body::schema_version(root, top);
	Receipt out;
	out.attempt_id = body::token(root, top, "attemptId", 200);
	out.result = read_one(kReceipts, root, top, "result");
	if (out.result == ReceiptResult::Accepted) out.remote_id = body::token(root, top, "remoteId", 200);
	else if (root.contains("remoteId")) body::fail("body.remoteId: only with accepted");
	if (out.result == ReceiptResult::Refused) out.reason = body::one_of(root, top, "reason", {"usage_limit", "rejected", "unavailable"});
	else if (root.contains("reason")) body::fail("body.reason: only with refused");
	if (root.contains("blockedUntil")) {
		if (out.reason != "usage_limit") body::fail("body.blockedUntil: only with usage_limit");
		std::int64_t until = 0;
		(void)body::iso_time(root, top, "blockedUntil", &until);
		out.blocked_until = until;
	}
	return out;
}

ClaimAsk read_claim(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "contractVersion", "attemptId", "ledgerEpoch", "nonce", "describe"});
	body::schema_version(root, top);
	ClaimAsk out;
	out.contract_version = body::token(root, top, "contractVersion", 64);
	out.attempt_id = body::token(root, top, "attemptId", 200);
	out.ledger_epoch = body::token(root, top, "ledgerEpoch", 64);
	out.nonce = body::text(root, top, "nonce", kNonceLength, kNonceLength);
	if (!lapilli::crypto::base64url_decode(out.nonce)) body::fail("body.nonce: expected 256 random bits in base64url");
	out.describe = fields::text_map(root, top, "describe", kMaxDescribe);
	return out;
}

Report read_report(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "attemptId", "sequence", "observedAt", "product", "health"});
	body::schema_version(root, top);
	Report out;
	out.attempt_id = body::token(root, top, "attemptId", 200);
	out.sequence = body::count(root, top, "sequence", 1'000'000'000);
	if (out.sequence == 0) body::fail("body.sequence: starts at 1");
	(void)body::iso_time(root, top, "observedAt", &out.observed_at);
	const auto& product = fields::object(root, top, "product");
	const std::string path = "body.product";
	body::strict(product, path, {"state", "pid", "startedAt"});
	out.product = read_one(kProducts, product, path, "state");
	out.pid = nullable_count(product, path, "pid", kMaxPid);
	if (out.pid) {
		//PID だけでは、終わった後に同じ番号を使った別のプロセスと見分けられない
		std::int64_t started = 0;
		(void)body::iso_time(product, path, "startedAt", &started);
		out.started_at = started;
	} else if (product.contains("startedAt")) {
		body::fail(path + ".startedAt: only with pid");
	}
	if (root.contains("health")) {
		const auto& health = fields::object(root, top, "health");
		body::strict(health, "body.health", {"httpStatus", "ok"});
		out.health = Health{body::count(health, "body.health", "httpStatus", 599), body::boolean(health, "body.health", "ok")};
	}
	return out;
}

std::string commit(const Json& object, const std::string& path) {
	auto value = body::token(object, path, "commit", 64);
	const bool hex = std::all_of(value.begin(), value.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
	if (!hex || (value.size() != 40 && value.size() != 64)) body::fail(path + ".commit: expected a commit");
	return value;
}

Json read_evidence(const Json& root) {
	const std::string path = "body.evidence";
	const auto& evidence = fields::object(root, "body", "evidence");
	body::strict(evidence, path, {"repository", "ref", "commit", "files", "filesProblem"});
	Json out{{"repository", body::token(evidence, path, "repository", 200)}, {"ref", body::token(evidence, path, "ref", 200)}, {"commit", commit(evidence, path)}};
	if (evidence.contains("files")) {
		if (evidence.contains("filesProblem")) body::fail(path + ".filesProblem: not with files");
		const auto& files = fields::object(evidence, path, "files");
		const auto at = path + ".files";
		body::strict(files, at, {"ref", "commit", "count"});
		out["files"] = Json{{"ref", body::token(files, at, "ref", 200)}, {"commit", commit(files, at)}, {"count", body::count(files, at, "count", 1000)}};
	}
	if (const auto problem = body::optional_token(evidence, path, "filesProblem", 64)) out["filesProblem"] = *problem;
	return out;
}

AnswerText read_answer(const Json& root) {
	const std::string path = "body.answer";
	const auto& answer = fields::object(root, "body", "answer");
	AnswerText out;
	if (answer.contains("problem")) {
		body::strict(answer, path, {"problem"});
		out.problem = body::token(answer, path, "problem", 64);
		return out;
	}
	body::strict(answer, path, {"text", "bytes", "cut"});
	out.text = body::text(answer, path, "text", 0, kMaxAnswerText);
	out.bytes = body::count(answer, path, "bytes", 1'000'000'000);
	out.cut = body::boolean(answer, path, "cut");
	return out;
}

Finish read_finish(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "attemptId", "outcome", "productStarted", "exitCode", "reason", "cleanup", "finishedAt", "evidence", "answer"});
	body::schema_version(root, top);
	Finish out;
	out.attempt_id = body::token(root, top, "attemptId", 200);
	out.outcome = read_one(kOutcomes, root, top, "outcome");
	out.product_started = body::boolean(root, top, "productStarted");
	out.exit_code = nullable_count(root, top, "exitCode", 4'294'967'295);
	out.reason = body::optional_token(root, top, "reason", 100);
	const auto& cleanup = fields::object(root, top, "cleanup");
	const std::string path = "body.cleanup";
	body::strict(cleanup, path, {"state", "remaining"});
	out.cleanup = read_one(kCleanups, cleanup, path, "state");
	out.remaining = nullable_count(cleanup, path, "remaining", 1'000'000);
	//調べられないのに「残り 0」とは書かせない
	const bool consistent = out.cleanup == Cleanup::Clean ? out.remaining == 0 : out.cleanup == Cleanup::Leftover ? out.remaining.value_or(0) > 0 : !out.remaining;
	if (!consistent) body::fail(path + ".remaining: does not match the state");
	(void)body::iso_time(root, top, "finishedAt", &out.finished_at);
	if (root.contains("evidence")) out.evidence = read_evidence(root);
	if (root.contains("answer")) out.answer = read_answer(root);
	return out;
}

} // namespace

namespace fields {

std::string sha256(const Json& object, const std::string& path, const char* key) {
	auto value = body::text(object, path, key, 64, 64);
	const bool hex = std::all_of(value.begin(), value.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
	if (!hex) body::fail(path + "." + key + ": expected lower-case SHA-256 hex");
	return value;
}

const Json& object(const Json& parent, const std::string& path, const char* key) {
	const auto it = parent.find(key);
	if (it == parent.end()) body::fail(path + "." + key + ": required");
	if (!it->is_object()) body::fail(path + "." + key + ": expected object");
	return *it;
}

std::vector<std::string> tokens(const Json& parent, const std::string& path, const char* key, std::size_t max_items, std::size_t max_length) {
	std::vector<std::string> out;
	std::set<std::string> seen;
	const auto& rows = body::array(parent, path, key, max_items);
	for (std::size_t i = 0; i < rows.size(); ++i) {
		const auto index = std::to_string(i);
		auto value = body::token(Json{{index, rows[i]}}, path + "." + key, index.c_str(), max_length);
		if (!seen.insert(value).second) body::fail(path + "." + key + "." + index + ": duplicated");
		out.push_back(std::move(value));
	}
	return out;
}

std::map<std::string, std::string> text_map(const Json& parent, const std::string& path, const char* key, std::size_t max_items) {
	const auto& rows = object(parent, path, key);
	const auto at = path + "." + key;
	if (rows.size() > max_items) body::fail(at + ": at most " + std::to_string(max_items) + " items");
	std::map<std::string, std::string> out;
	for (const auto& [name, value] : rows.items()) {
		(void)body::token(Json{{"name", name}}, at, "name", 64);
		out.emplace(name, body::text(rows, at, name.c_str(), 1, 200));
	}
	return out;
}

} // namespace fields

std::string_view name_of(Kind value) { return name_in(kKinds, value); }
std::string_view name_of(ReceiptResult value) { return name_in(kReceipts, value); }
std::string_view name_of(ProductState value) { return name_in(kProducts, value); }
std::string_view name_of(Outcome value) { return name_in(kOutcomes, value); }
std::string_view name_of(Cleanup value) { return name_in(kCleanups, value); }

std::optional<Kind> parse_kind(std::string_view text) {
	for (const auto& [value, name] : kKinds) {
		if (name == text) return value;
	}
	return std::nullopt;
}

Json input_json(const std::map<std::string, Json>& input) {
	Json out = Json::object();
	for (const auto& [key, value] : input) out[key] = value;
	return out;
}

std::string request_hash(const Submission& submission) {
	//配列にすれば、欄の境目が動いて別の中身が同じ文字列になることは無い。input は名前の順
	const Json parts = Json::array({"cc-session-run-request/1", submission.workflow_id, submission.workflow_version, submission.definition_hash, submission.service, submission.operation,
		submission.profile, submission.target, input_json(submission.input)});
	return lapilli::crypto::sha256_hex(lapilli::json::stringify(parts));
}

std::string finish_hash(const Finish& finish) {
	const auto number = [](const std::optional<std::int64_t>& value) { return value ? Json(*value) : Json(nullptr); };
	Json parts = Json::array({name_of(finish.outcome), finish.product_started, number(finish.exit_code), finish.reason ? Json(*finish.reason) : Json(nullptr), name_of(finish.cleanup),
		number(finish.remaining), finish.finished_at});
	if (finish.evidence) parts.push_back(*finish.evidence);
	return lapilli::crypto::sha256_hex(lapilli::json::stringify(parts));
}

nexus::Parsed<Submission> parse_submission(std::string_view text) { return fields::parse_with<Submission>(text, kMaxBody, read_submission); }
nexus::Parsed<LaunchAsk> parse_launch(std::string_view text) { return fields::parse_with<LaunchAsk>(text, kMaxBody, read_launch); }
nexus::Parsed<Receipt> parse_receipt(std::string_view text) { return fields::parse_with<Receipt>(text, kMaxBody, read_receipt); }
nexus::Parsed<ClaimAsk> parse_claim(std::string_view text) { return fields::parse_with<ClaimAsk>(text, kMaxBody, read_claim); }
nexus::Parsed<Report> parse_report(std::string_view text) { return fields::parse_with<Report>(text, kMaxBody, read_report); }
nexus::Parsed<Finish> parse_finish(std::string_view text) { return fields::parse_with<Finish>(text, kMaxFinishBody, read_finish); }

} // namespace concordia::session_runs
