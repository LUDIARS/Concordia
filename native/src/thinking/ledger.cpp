// Domain: delegated-thinking
// @spec 管制の考える仕事を、環境の Nexus に委託する台帳 (C++ 版)
#include "thinking/ledger.hpp"

#include "shared/iso_time.hpp"
#include "thinking/package.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <utility>
#include <variant>

namespace concordia::thinking {

namespace {

constexpr std::int64_t kLeaseMs = 2 * 60'000;	//この間に知らせが無ければ、画面で遅れと見せる
constexpr std::int64_t kGraceMs = 5 * 60'000;	//仕事の上限を過ぎてから、答えを待つ長さ
constexpr std::int64_t kUnaskedMs = 60 * 60'000;	//頼んだ側が見に来なければ、要らなくなった仕事とみなす
constexpr std::int64_t kAskedEveryMs = 60'000;	//見に来た時刻を書く間隔
constexpr std::int64_t kKeepMs = 30LL * 24 * 60 * 60'000;	//本文を消した行を残す長さ
constexpr std::size_t kMinClaim = 32;
constexpr std::size_t kMaxClaim = 128;
constexpr std::size_t kMaxReads = 16;

constexpr const char* kTables = R"(
CREATE TABLE IF NOT EXISTS thinking_works(
  id TEXT PRIMARY KEY, feature TEXT NOT NULL, work_key TEXT NOT NULL,
  state TEXT NOT NULL CHECK(state IN ('waiting','running','answered','closed')),
  read_kind TEXT NOT NULL, role TEXT NOT NULL, structured INTEGER NOT NULL, needs_web INTEGER NOT NULL, needs_images INTEGER NOT NULL, timeout_ms INTEGER NOT NULL,
  input TEXT, input_sha256 TEXT NOT NULL, input_bytes INTEGER NOT NULL, estimate TEXT, reservation TEXT,
  created_at INTEGER NOT NULL, start_by INTEGER, asked_at INTEGER NOT NULL,
  worker TEXT, claim_sha256 TEXT UNIQUE, claimed_at INTEGER, lease_until INTEGER,
  model TEXT, usage TEXT, reply TEXT, reply_sha256 TEXT, answered_at INTEGER, closed_at INTEGER, reason TEXT
);
CREATE UNIQUE INDEX IF NOT EXISTS thinking_works_live ON thinking_works(feature, work_key) WHERE state<>'closed';
CREATE INDEX IF NOT EXISTS thinking_works_order ON thinking_works(state, created_at);
)";

//入力と答えの本文のほか。大きい入力を、毎回は読まない
constexpr const char* kColumns = "id,feature,work_key,state,read_kind,role,structured,timeout_ms,input_sha256,input_bytes,created_at,start_by,asked_at,worker,claimed_at,lease_until,reply_sha256,reservation";

lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
	ensure_ledger_schema(db);
	return db;
}

const std::vector<std::string>& integers() {
	static const std::vector<std::string> columns = {"structured", "needs_web", "needs_images", "timeout_ms", "input_bytes", "created_at", "start_by", "asked_at", "claimed_at", "lease_until", "answered_at", "closed_at", "n", "overdue"};
	return columns;
}

std::string text(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }
std::int64_t number(const Json& row, const char* column) { return row.at(column).is_null() ? 0 : row.at(column).get<std::int64_t>(); }
bool can(const Json& params, const char* what) { return params.contains(what) && params.at(what) == true; }

Reply failed(std::string reason, Outcome outcome = Outcome::Failed) {
	Reply out;
	out.outcome = outcome;
	out.reason = std::move(reason);
	return out;
}
Answer refused(int status, const std::string& error) { return {status, Json{{"error", error}}}; }

//claim は環境が作った乱数。短い物や読めない物は鍵にしない
bool is_claim(const std::string& value) {
	return value.size() >= kMinClaim && value.size() <= kMaxClaim && std::all_of(value.begin(), value.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; });
}

Json offer(const Json& row) {
	const auto bytes = number(row, "input_bytes");
	const auto part = static_cast<std::int64_t>(kPartBytes);
	Json out{{"contract", kContract}, {"id", row.at("id")}, {"feature", row.at("feature")}, {"role", row.at("role")}, {"inputSha256", row.at("input_sha256")}, {"inputBytes", bytes}, {"parts", (bytes + part - 1) / part},
		{"timeoutMs", row.at("timeout_ms")}, {"leaseMs", kLeaseMs}};
	if (const auto read = text(row, "read_kind"); !read.empty()) out["read"] = read;
	return out;
}

//この環境に渡してよい仕事の種類。reads (読める物の名前) を言った環境には読む仕事だけを、言わない環境には考える仕事だけを渡す
struct Kinds {
	std::string where;
	std::vector<Json> values;
};
Kinds kinds_of(const Json& params) {
	const auto reads = params.find("reads");
	if (reads == params.end()) return {"read_kind=''", {}};
	Kinds out;
	if (reads->is_array() && reads->size() <= kMaxReads) {
		for (const auto& kind : *reads) {
			if (kind.is_string() && !kind.get<std::string>().empty()) out.values.push_back(kind);
		}
	}
	if (out.values.empty()) return {"0", {}};
	for (std::size_t i = 0; i < out.values.size(); ++i) out.where += i == 0 ? "?" : ",?";
	out.where = "read_kind IN (" + out.where + ")";
	return out;
}

//答えの返事が無いまま、仕事の上限も過ぎた
bool overdue(const Json& row, std::int64_t now) { return now > number(row, "claimed_at") + number(row, "timeout_ms") + kGraceMs; }

void close(org::Tx& tx, const Json& row, std::int64_t now, const Json& reason) {
	tx.exec("UPDATE thinking_works SET state='closed',input=NULL,reply=NULL,closed_at=?,reason=COALESCE(?,reason) WHERE id=?", {now, reason, row.at("id")});
}

} // namespace

void ensure_ledger_schema(lapilli::sqlite::Database& db) { db.exec(kTables); }

Ledger::Ledger(lapilli::sqlite::Database db, Options options) : store_(prepared(std::move(db)), integers()), options_(std::move(options)), started_at_(options_.clock.now_ms()) {}

void Ledger::log(const std::string& text) const {
	if (options_.log) options_.log("thinking: " + text);
}

//見に来なくなった仕事を終える。上げ直した直後は、頼んだ側がまだ見に来ていないだけかもしれない
void Ledger::drop_unasked(org::Tx& tx, std::int64_t now) const {
	tx.exec("DELETE FROM thinking_works WHERE state='closed' AND closed_at<?", {now - kKeepMs});
	if (now - started_at_ < kUnaskedMs) return;
	tx.exec("UPDATE thinking_works SET state='closed',input=NULL,reply=NULL,closed_at=?,reason='unasked' WHERE state<>'closed' AND asked_at<?", {now, now - kUnaskedMs});
}

//同じ名前の仕事があれば様子を見て、無ければ make の作る物を置く。make が Reply を返せば、置かずにそれを答える
template <class Make>
std::optional<Reply> Ledger::take(const std::string& feature, const std::string& key, Make&& make) {
	const auto at = now();
	return store_.write([&](org::Tx& tx) -> std::optional<Reply> {
		const auto row = tx.first(std::string("SELECT reply,") + kColumns + " FROM thinking_works WHERE feature=? AND work_key=? AND state<>'closed'", {feature, key});
		if (row) {
			const auto state = text(*row, "state");
			if (state == "answered") {
				auto reply = reply_of(lapilli::json::parse(text(*row, "reply")));
				close(tx, *row, at, nullptr);
				return reply;
			}
			if (state == "running" && overdue(*row, at)) {
				close(tx, *row, at, "unknown");
				log("no answer from " + text(*row, "worker") + " for " + text(*row, "id"));
				return failed("unknown");
			}
			if (state == "waiting" && !row->at("start_by").is_null() && number(*row, "start_by") <= at) {
				close(tx, *row, at, "expired");
				return failed("expired");
			}
			if (number(*row, "asked_at") < at - kAskedEveryMs) tx.exec("UPDATE thinking_works SET asked_at=? WHERE id=?", {at, row->at("id")});
			return std::nullopt;
		}
		if (!options_.open()) return failed("closed", Outcome::Unavailable);
		std::variant<Order, Reply> made = make();
		if (auto* const refusal = std::get_if<Reply>(&made)) return std::move(*refusal);
		const auto& order = std::get<Order>(made);
		if (order.input.size() > kMaxPackageBytes) return failed("too_large");
		drop_unasked(tx, at);
		tx.exec("INSERT INTO thinking_works(id,feature,work_key,state,read_kind,role,structured,needs_web,needs_images,timeout_ms,input,input_sha256,input_bytes,estimate,created_at,start_by,asked_at) VALUES (?,?,?,'waiting',?,?,?,?,?,?,?,?,?,?,?,?,?)",
			{options_.clock.id("think"), feature, key, order.read, order.role, order.structured ? 1 : 0, order.needs_web ? 1 : 0, order.needs_images ? 1 : 0, order.timeout_ms, order.input, lapilli::crypto::sha256_hex(order.input),
				static_cast<std::int64_t>(order.input.size()), order.estimate.is_null() ? Json(nullptr) : Json(lapilli::json::stringify(order.estimate)), at, order.wait_ms ? Json(at + *order.wait_ms) : Json(nullptr), at});
		return std::nullopt;
	});
}

std::optional<Reply> Ledger::ask(const Work& work) {
	return take(work.feature, work.key, [&]() -> std::variant<Order, Reply> {
		if (options_.budget) {
			if (auto reason = options_.budget->refusal()) return failed(std::move(*reason), Outcome::BudgetRefused);
		}
		return Order{work.feature, work.key, "", work.role, work.schema.has_value(), work.web_search_uses > 0 || work.web_fetch_uses > 0, !work.images.empty(), work.timeout_ms, work.wait_ms, pack(work),
			options_.budget ? options_.budget->estimate(work) : Json(nullptr)};
	});
}

std::optional<Reply> Ledger::read(const ReadWork& work) {
	return take(work.feature, work.key, [&]() -> std::variant<Order, Reply> { return Order{work.feature, work.key, work.kind, "", true, false, false, work.timeout_ms, work.wait_ms, pack(work), nullptr}; });
}

void Ledger::cancel(const std::string& feature, const std::string& key) {
	store_.write([&](org::Tx& tx) {
		const auto row = tx.first("SELECT id FROM thinking_works WHERE feature=? AND work_key=? AND state<>'closed'", {feature, key});
		if (row) close(tx, *row, now(), "cancelled");
		return row.has_value();
	});
}

std::string Ledger::waiting_notice(const std::string& feature, const std::string& key) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT state,lease_until FROM thinking_works WHERE feature=? AND work_key=? AND state<>'closed'", {feature, key}); });
	const auto state = row ? text(*row, "state") : std::string();
	if (state == "answered") return {};
	if (state == "running") return number(*row, "lease_until") < now() ? "考えている環境からの知らせが途切れています。答えを待っています。" : "環境の AI が考えています。";
	if (!options_.open()) return "考える仕事を受ける環境がつながるのを待っています。";
	return row ? "考える環境の空きを待っています。" : "";
}

Answer Ledger::answer(const std::string& worker, const Json& params) {
	if (worker.empty() || !params.is_object()) return refused(400, "invalid_body");
	const auto claim = text(params, "claim");
	const auto op = text(params, "op");
	if (!is_claim(claim)) return refused(400, "invalid_claim");
	if (op == "next") return next(worker, claim, params);
	const auto row = store_.read([&](org::Tx& tx) { return tx.first(std::string("SELECT ") + (op == "part" ? "input," : "") + kColumns + " FROM thinking_works WHERE id=? AND worker=? AND claim_sha256=?", {text(params, "id"), worker, lapilli::crypto::sha256_hex(claim)}); });
	//番号・環境・鍵のどれが違うかは言わない
	if (!row) return refused(404, "work_not_found");
	if (op == "finish") return finish(*row, params);
	if (text(*row, "state") != "running" || overdue(*row, now())) return refused(409, "work_ended");
	if (op == "part") return part(*row, params);
	if (op == "beat") return beat(*row);
	return refused(400, "invalid_op");
}

//予算で止めた仕事は、渡さずに答える
void Ledger::refuse(const Json& row, const std::string& reason) {
	const auto reply = lapilli::json::stringify(reply_json(failed(reason, Outcome::BudgetRefused)));
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE thinking_works SET state='answered',input=NULL,reply=?,answered_at=?,reason=? WHERE id=? AND state='waiting'", {reply, now(), reason, row.at("id")}); });
	log("budget refused " + text(row, "id") + " (" + reason + ")");
}

Answer Ledger::next(const std::string& worker, const std::string& claim, const Json& params) {
	const auto key = lapilli::crypto::sha256_hex(claim);
	const auto kinds = kinds_of(params);
	while (true) {
		const auto at = now();
		const auto picked = store_.read([&](org::Tx& tx) -> std::optional<Json> {
			if (tx.first("SELECT id FROM thinking_works WHERE claim_sha256=?", {key})) return std::nullopt;
			std::vector<Json> values = kinds.values;
			values.insert(values.end(), {at, can(params, "web") ? 1 : 0, can(params, "images") ? 1 : 0});
			return tx.first(std::string("SELECT estimate,") + kColumns + " FROM thinking_works WHERE state='waiting' AND " + kinds.where + " AND (start_by IS NULL OR start_by>?) AND (needs_web=0 OR ?=1) AND (needs_images=0 OR ?=1) ORDER BY created_at,id LIMIT 1", values);
		});
		//予算の記録は別の書き込みなので、渡す書き込みより先に予約する
		std::string reservation;
		if (picked && options_.budget && text(*picked, "read_kind").empty()) {
			const auto hold = options_.budget->reserve(text(*picked, "feature"), lapilli::json::try_parse(text(*picked, "estimate")).value_or(Json(nullptr)), number(*picked, "timeout_ms") + 2 * kGraceMs);
			if (hold.id.empty()) {
				refuse(*picked, hold.reason);
				continue;
			}
			reservation = hold.id;
		}
		bool given = false;
		const auto out = store_.write([&](org::Tx& tx) -> std::optional<Answer> {
			//前の返事を失った聞き直しには、同じ仕事を返す
			if (const auto held = tx.first(std::string("SELECT ") + kColumns + " FROM thinking_works WHERE claim_sha256=?", {key})) {
				if (text(*held, "worker") != worker || text(*held, "state") != "running" || overdue(*held, at)) return refused(409, "claim_used");
				return Answer{200, Json{{"work", offer(*held)}}};
			}
			if (!picked) return Answer{200, Json{{"work", nullptr}}};
			given = tx.exec("UPDATE thinking_works SET state='running',worker=?,claim_sha256=?,claimed_at=?,lease_until=?,reservation=? WHERE id=? AND state='waiting'",
				{worker, key, at, at + kLeaseMs, reservation.empty() ? Json(nullptr) : Json(reservation), picked->at("id")}) == 1;
			//先にほかの環境が受けたか、頼んだ側がやめた。次を探す
			if (!given) return std::nullopt;
			return Answer{200, Json{{"work", offer(*picked)}}};
		});
		if (!given && !reservation.empty()) options_.budget->release(reservation);
		if (out) return *out;
	}
}

Answer Ledger::part(const Json& row, const Json& params) const {
	const auto input = text(row, "input");
	const auto index = params.find("part");
	const auto parts = static_cast<std::int64_t>((input.size() + kPartBytes - 1) / kPartBytes);
	if (index == params.end() || !index->is_number_integer() || *index < 0 || *index >= parts) return refused(400, "invalid_part");
	const auto from = index->get<std::size_t>() * kPartBytes;
	return {200, Json{{"part", *index}, {"base64", lapilli::crypto::base64_encode(std::string_view(input).substr(from, kPartBytes))}}};
}

Answer Ledger::beat(const Json& row) {
	const auto until = now() + kLeaseMs;
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE thinking_works SET lease_until=? WHERE id=? AND state='running'", {until, row.at("id")}); });
	return {200, Json{{"leaseMs", kLeaseMs}}};
}

Answer Ledger::finish(const Json& row, const Json& params) {
	const auto body = params.value("result", Json(nullptr));
	if (text(params, "inputSha256") != text(row, "input_sha256")) return refused(409, "input_mismatch");
	auto read = read_verdict(body, number(row, "structured") == 1, !text(row, "read_kind").empty());
	if (const auto* why = std::get_if<std::string>(&read)) return refused(400, *why);
	const auto& verdict = std::get<Verdict>(read);
	//答えを受け取れない仕事 (取り消した物など) でも、使った分は数える
	if (const auto reservation = text(row, "reservation"); options_.budget && !reservation.empty()) {
		if (verdict.reply.outcome == Outcome::Unavailable && verdict.usage.is_null()) options_.budget->release(reservation);
		else options_.budget->settle(reservation, verdict.reply.model, verdict.usage);
	}
	const auto reply = lapilli::json::stringify(reply_json(verdict.reply));
	if (reply.size() > kMaxReplyBytes) return refused(413, "result_too_large");
	const auto hash = lapilli::crypto::sha256_hex(reply);
	const auto at = now();
	return store_.write([&](org::Tx& tx) -> Answer {
		const auto latest = tx.first(std::string("SELECT ") + kColumns + " FROM thinking_works WHERE id=?", {row.at("id")});
		if (!latest) return refused(404, "work_not_found");
		//返事を失った送り直しは、同じ中身なら受け取った物とする
		if (!latest->at("reply_sha256").is_null()) return text(*latest, "reply_sha256") == hash ? Answer{200, Json{{"result", "duplicate"}}} : refused(409, "result_conflict");
		if (text(*latest, "state") != "running") return refused(409, "work_ended");
		tx.exec("UPDATE thinking_works SET state='answered',input=NULL,reply=?,reply_sha256=?,model=?,usage=?,answered_at=?,reason=? WHERE id=?",
			{reply, hash, verdict.reply.model, lapilli::json::stringify(verdict.usage), at, verdict.reply.reason, row.at("id")});
		return {200, Json{{"result", "accepted"}}};
	});
}

Json Ledger::view() {
	const auto at = now();
	return store_.read([&](org::Tx& tx) {
		const auto count = [&](const char* where, const std::vector<Json>& values) { return tx.first(std::string("SELECT count(*) AS n FROM thinking_works WHERE ") + where, values)->at("n"); };
		const auto oldest = tx.first("SELECT created_at FROM thinking_works WHERE state='waiting' ORDER BY created_at LIMIT 1");
		return Json{{"open", options_.open()}, {"waiting", count("state='waiting'", {})}, {"running", count("state='running' AND lease_until>=?", {at})}, {"overdue", count("state='running' AND lease_until<?", {at})},
			{"oldestWaitingAt", oldest ? Json(shared::format_iso_ms(number(*oldest, "created_at"))) : Json(nullptr)}};
	});
}

} // namespace concordia::thinking
