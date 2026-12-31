// Domain: review-relay
// @implements SPEC-CC-REVIEW-RELAY-LEDGER
#include "review_relay/ledger.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <expected>
#include <utility>
#include <vector>

namespace concordia::review_relay {

namespace {

constexpr int kMostGiven = 8;	//1 度に渡す数
constexpr int kMostListed = 200;
constexpr std::int64_t kHeardEveryMs = 60'000;	//声を聞いた時刻を書く間隔
constexpr std::size_t kMostKey = 128;
constexpr std::size_t kMostWord = 64;

constexpr const char* kTables = R"(
CREATE TABLE IF NOT EXISTS review_orders(
  id TEXT PRIMARY KEY, idempotency_key TEXT NOT NULL UNIQUE, worker TEXT NOT NULL, kind TEXT NOT NULL CHECK(kind IN ('submit','review')),
  ask TEXT NOT NULL, ask_sha256 TEXT NOT NULL, requested_by TEXT NOT NULL,
  state TEXT NOT NULL CHECK(state IN ('waiting','asking','reviewing','closed')),
  created_at INTEGER NOT NULL, start_by INTEGER NOT NULL, began_at INTEGER, heard_at INTEGER, before_job TEXT,
  pr TEXT, outcome TEXT, result TEXT, reason TEXT, closed_at INTEGER
);
CREATE INDEX IF NOT EXISTS review_orders_open ON review_orders(worker, state, created_at);
)";

const std::vector<std::string>& integers() {
	static const std::vector<std::string> columns = {"created_at", "start_by", "began_at", "heard_at", "closed_at", "n"};
	return columns;
}

lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
	ensure_schema(db);
	return db;
}

Answer refused(int status, const std::string& error) { return {status, Json{{"error", error}}}; }
std::string column(const Json& row, const char* name) { return org::text_of(row, name).value_or(""); }
Json parsed(const Json& row, const char* name) { return row.at(name).is_null() ? Json(nullptr) : lapilli::json::parse(column(row, name)); }
Json time_of(const Json& row, const char* name) { return row.at(name).is_null() ? Json(nullptr) : Json(shared::format_iso_ms(row.at(name).get<std::int64_t>())); }

//理由の語。人の文や、PC の中の場所を通さない
bool is_word(const std::string& text) {
	return !text.empty() && text.size() <= kMostWord && std::ranges::all_of(text, [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
}
bool is_key(const std::string& text) {
	return text.size() >= 8 && text.size() <= kMostKey && std::ranges::all_of(text, [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == ':'; });
}

//Revisor が受け付けた PR。{localPrId, number, headSha, jobId?}
std::optional<Json> read_pr(const Json& params) {
	const auto it = params.find("pr");
	if (it == params.end() || !it->is_object()) return std::nullopt;
	const auto number = it->find("number");
	const auto job = text_of(*it, "jobId");
	if (!is_local_pr_id(text_of(*it, "localPrId")) || !is_commit(text_of(*it, "headSha")) || number == it->end() || !number->is_number_integer() || *number < 1 || (!job.empty() && !is_word(job))) return std::nullopt;
	return Json{{"localPrId", it->at("localPrId")}, {"number", *number}, {"headSha", it->at("headSha")}, {"jobId", job.empty() ? Json(nullptr) : Json(job)}};
}

//ワーカーが読んだ、審査の終わりの様子から、結論を決める。ワーカーは結論を言わない
struct Judged {
	std::string outcome;	//passed・not_passed・superseded・unknown
	Json result;
};
std::optional<Judged> judge(const Json& pr, const Json& params) {
	const auto it = params.find("review");
	if (it == params.end() || !it->is_object()) return std::nullopt;
	const auto check = text_of(*it, "checkStatus");
	const auto status = text_of(*it, "prStatus");
	const auto head = text_of(*it, "headSha");
	const auto reviewed = text_of(*it, "reviewedHeadSha");
	if (!is_word(check) || !is_word(status) || !is_commit(head) || (!reviewed.empty() && !is_commit(reviewed))) return std::nullopt;
	const auto asked = text_of(pr, "headSha");
	//頼んだ head と違う head の結果は、良くても悪くても、この頼みの答えにしない
	const bool same = head == asked && (reviewed.empty() || reviewed == asked);
	const bool ended = check != "queued" && check != "running";
	if (same && !ended && status == "open") return std::nullopt;	//まだ終わっていない
	//どの head を見た合格かを言わない物は、合格にしない
	Judged out{.outcome = !same || !ended ? "superseded" : check != "test_ok" ? "not_passed" : reviewed == asked ? "passed" : "unknown",
		.result = {{"checkStatus", check}, {"prStatus", status}, {"headSha", head}, {"reviewedHeadSha", reviewed.empty() ? Json(nullptr) : Json(reviewed)}}};
	return out;
}

Json shown(const Json& row) {
	auto ask = parsed(row, "ask");
	ask.erase("body");	//長い本文は一覧に出さない
	return Json{{"id", row.at("id")}, {"idempotencyKey", row.at("idempotency_key")}, {"worker", row.at("worker")}, {"kind", row.at("kind")}, {"ask", std::move(ask)}, {"requestedBy", row.at("requested_by")}, {"state", row.at("state")},
		{"createdAt", time_of(row, "created_at")}, {"startBy", time_of(row, "start_by")}, {"beganAt", time_of(row, "began_at")}, {"heardAt", time_of(row, "heard_at")}, {"pr", parsed(row, "pr")}, {"outcome", row.at("outcome")},
		{"result", parsed(row, "result")}, {"reason", row.at("reason")}, {"closedAt", time_of(row, "closed_at")}};
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) { db.exec(kTables); }

Ledger::Ledger(lapilli::sqlite::Database db, Options options) : store_(prepared(std::move(db)), integers()), options_(std::move(options)) {}

void Ledger::log(const std::string& text) const {
	if (options_.log) options_.log("review relay: " + text);
}

//始めないまま時間を過ぎた頼みと、始めたまま黙った頼みを閉じる
void Ledger::sweep(org::Tx& tx, std::int64_t now) {
	tx.exec("UPDATE review_orders SET state='closed',outcome='expired',closed_at=? WHERE state='waiting' AND start_by<=?", {now, now});
	tx.exec("UPDATE review_orders SET state='closed',outcome='unknown',closed_at=? WHERE (state='asking' AND began_at<?) OR (state='reviewing' AND heard_at<?)", {now, now - kAskMs, now - kSilentMs});
	tx.exec("DELETE FROM review_orders WHERE state='closed' AND closed_at<?", {now - kKeepMs});
}

Answer Ledger::order(const Json& body, const std::string& by) {
	const auto worker = text_of(body, "worker");
	const auto kind = text_of(body, "kind");
	const auto key = text_of(body, "idempotencyKey");
	if (!body.is_object() || body.size() != 4 || worker.empty() || !is_key(key) || !body.contains("ask")) return refused(400, "invalid_body");
	const auto ask = read_ask(kind, body.at("ask"));
	if (!ask) return {400, Json{{"error", "invalid_ask"}, {"field", ask.error()}}};
	const auto text = lapilli::json::stringify(*ask);
	const auto hash = lapilli::crypto::sha256_hex(lapilli::json::stringify(Json::array({worker, kind, *ask})));
	const auto at = now();
	return store_.write([&](org::Tx& tx) -> Answer {
		sweep(tx, at);
		if (const auto held = tx.first("SELECT * FROM review_orders WHERE idempotency_key=?", {key})) {
			if (column(*held, "ask_sha256") != hash) return refused(409, "conflict");
			return {200, Json{{"ok", true}, {"duplicate", true}, {"order", shown(*held)}}};
		}
		if (!options_.trusted || !options_.trusted(worker)) return refused(409, "worker_not_allowed");
		if (tx.first("SELECT count(*) AS n FROM review_orders WHERE worker=? AND state<>'closed'", {worker})->at("n") >= Json(kMostOpen)) return refused(429, "too_many_orders");
		const auto id = options_.clock.id("review");
		tx.exec("INSERT INTO review_orders(id,idempotency_key,worker,kind,ask,ask_sha256,requested_by,state,created_at,start_by) VALUES (?,?,?,?,?,?,?,'waiting',?,?)", {id, key, worker, kind, text, hash, by, at, at + kWaitMs});
		return {202, Json{{"ok", true}, {"duplicate", false}, {"order", shown(*tx.first("SELECT * FROM review_orders WHERE id=?", {id}))}}};
	});
}

std::optional<Json> Ledger::find(const std::string& id) {
	return store_.write([&](org::Tx& tx) -> std::optional<Json> {
		sweep(tx, now());
		const auto row = tx.first("SELECT * FROM review_orders WHERE id=?", {id});
		return row ? std::optional(shown(*row)) : std::nullopt;
	});
}

Json Ledger::list() {
	return store_.write([&](org::Tx& tx) {
		sweep(tx, now());
		Json out = Json::array();
		for (const auto& row : tx.query("SELECT * FROM review_orders ORDER BY state='closed',created_at DESC,rowid DESC LIMIT ?", {kMostListed})) out.push_back(shown(row));
		return out;
	});
}

Answer Ledger::answer(const std::string& worker, const std::string& body) {
	const auto params = lapilli::json::try_parse(body);
	if (worker.empty() || !params || !params->is_object() || text_of(*params, "contract") != kContract) return refused(400, "invalid_body");
	const auto op = text_of(*params, "op");
	if (op == "work") return work(worker);
	//ほかのワーカーの頼みは、有る事も言わない
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM review_orders WHERE id=? AND worker=?", {text_of(*params, "id"), worker}); });
	if (!row) return refused(404, "order_not_found");
	if (op == "begin") return begin(*row, *params);
	if (op == "accepted") return accepted(*row, *params);
	if (op == "close") return close(*row, *params);
	return refused(400, "invalid_op");
}

Answer Ledger::work(const std::string& worker) {
	const auto at = now();
	return store_.write([&](org::Tx& tx) {
		sweep(tx, at);
		Json orders = Json::array();
		//審査を待つ物が多くても新しい頼みが渡るように、数を分ける
		for (const char* states : {"state IN ('asking','reviewing')", "state='waiting'"}) {
			for (const auto& row : tx.query(std::string("SELECT * FROM review_orders WHERE worker=? AND ") + states + " ORDER BY COALESCE(heard_at,created_at),created_at,rowid LIMIT ?", {worker, kMostGiven})) {
				orders.push_back(Json{{"id", row.at("id")}, {"kind", row.at("kind")}, {"state", row.at("state")}, {"ask", parsed(row, "ask")}, {"before", row.at("before_job")}, {"pr", parsed(row, "pr")}});
				if (!row.at("heard_at").is_null() && row.at("heard_at").get<std::int64_t>() < at - kHeardEveryMs) tx.exec("UPDATE review_orders SET heard_at=? WHERE id=?", {at, row.at("id")});
			}
		}
		return Answer{200, Json{{"orders", std::move(orders)}}};
	});
}

//Revisor に頼む直前。ここから先は、始まったかもしれない物として扱う。before は、やり直しを頼む前の審査の番号
Answer Ledger::begin(const Json& row, const Json& params) {
	const auto before = text_of(params, "before");
	if (!before.empty() && !is_word(before)) return refused(400, "invalid_before");
	const auto at = now();
	return store_.write([&](org::Tx& tx) -> Answer {
		if (tx.exec("UPDATE review_orders SET state='asking',began_at=?,heard_at=?,before_job=? WHERE id=? AND state='waiting' AND start_by>?", {at, at, before.empty() ? Json(nullptr) : Json(before), row.at("id"), at}) == 1) return {200, Json{{"state", "asking"}}};
		return refused(409, "order_moved");
	});
}

Answer Ledger::accepted(const Json& row, const Json& params) {
	const auto pr = read_pr(params);
	if (!pr) return refused(400, "invalid_pr");
	const auto ask = parsed(row, "ask");
	if (row.at("kind") == Json(kReview) && (pr->at("localPrId") != ask.at("localPrId") || pr->at("headSha") != ask.at("headSha"))) return refused(409, "other_review");
	const auto at = now();
	const auto text = lapilli::json::stringify(*pr);
	return store_.write([&](org::Tx& tx) -> Answer {
		if (tx.exec("UPDATE review_orders SET state='reviewing',heard_at=?,pr=? WHERE id=? AND state='asking'", {at, text, row.at("id")}) == 1) return {200, Json{{"state", "reviewing"}}};
		return refused(409, "order_moved");
	});
}

Answer Ledger::close(const Json& row, const Json& params) {
	std::string outcome = "failed";
	Json result(nullptr);
	Json reason(nullptr);
	if (row.at("state") == Json("closed")) return refused(409, "order_moved");
	if (params.contains("review")) {
		if (row.at("state") != Json("reviewing")) return refused(409, "order_moved");
		auto judged = judge(parsed(row, "pr"), params);
		if (!judged) return refused(400, "invalid_review");
		outcome = std::move(judged->outcome);
		result = std::move(judged->result);
	} else {
		reason = text_of(params, "reason");
		if (!is_word(reason.get<std::string>())) return refused(400, "invalid_reason");
	}
	const auto at = now();
	return store_.write([&](org::Tx& tx) -> Answer {
		if (tx.exec("UPDATE review_orders SET state='closed',outcome=?,result=?,reason=?,heard_at=?,closed_at=? WHERE id=? AND state=?", {outcome, result.is_null() ? Json(nullptr) : Json(lapilli::json::stringify(result)), reason, at, at, row.at("id"), row.at("state")}) != 1) return refused(409, "order_moved");
		log(column(row, "id") + " " + outcome);
		return {200, Json{{"state", "closed"}, {"outcome", outcome}}};
	});
}

} // namespace concordia::review_relay
