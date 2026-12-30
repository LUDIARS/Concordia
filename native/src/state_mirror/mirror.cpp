// Domain: state-mirror
// @spec 子から受けた状態の写し
#include "state_mirror/mirror.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <utility>
#include <vector>

namespace concordia::state_mirror {

namespace {

constexpr std::int64_t kKeptReceipts = 256;
constexpr std::size_t kKeptEpochs = 16;
constexpr const char* kCurrent = "current";
constexpr const char* kSyncing = "syncing";
constexpr const char* kConflict = "conflict";

const std::vector<std::string>& integers() {
	static const std::vector<std::string> columns = {"id", "generation", "sequence", "part", "observed_at", "clock_ahead", "unreadable", "received_at", "removed_at", "at"};
	return columns;
}
std::int64_t number(const Json& row, const char* column) { return row.at(column).get<std::int64_t>(); }
std::string text(const Json& row, const char* column) { return row.at(column).get<std::string>(); }
Json time_json(const Json& value) { return value.is_null() ? Json(nullptr) : Json(shared::format_iso_ms(value.get<std::int64_t>())); }

struct Stream {
	std::int64_t id = 0;
	std::int64_t generation = 0;
	std::string epoch;
	Json closed = Json::array();	//閉じた epoch。遅れて来た物を、新しい物と取り違えないため
	std::int64_t sequence = 0;	//ここまで続けて受けた
	std::string phase = kSyncing;
	std::int64_t part = 0;	//取り直しの途中なら、受けた部分の番号
	Json observed_at;
	bool clock_ahead = false;
	std::int64_t unreadable = 0;
};

Json answer(bool accepted, std::int64_t sequence, bool resync, const char* reason = nullptr) {
	Json out{{"accepted", accepted}, {"sequence", sequence}, {"resync", resync}};
	if (reason != nullptr) out["reason"] = reason;
	return out;
}

//1 つの取引の中の仕事
struct Receiving {
	org::Tx& tx;
	std::int64_t now;
	const Envelope& envelope;
	const std::string digest;
	Stream stream;

	bool find() {
		const auto row = tx.first("SELECT * FROM state_mirror_streams WHERE environment_id=? AND worker_id=? AND source=?", {envelope.environment_id, envelope.worker_id, envelope.source});
		if (!row) return false;
		stream = {number(*row, "id"), number(*row, "generation"), text(*row, "epoch"), Json::parse(text(*row, "closed_epochs")), number(*row, "sequence"), text(*row, "phase"), number(*row, "part"),
			row->at("observed_at"), number(*row, "clock_ahead") == 1, number(*row, "unreadable")};
		return true;
	}
	void event(const char* kind, const std::string& detail) const {
		tx.exec("INSERT INTO state_mirror_events (stream, at, kind, detail) VALUES (?,?,?,?)", {stream.id, now, kind, detail});
	}
	void save() const {
		tx.exec("UPDATE state_mirror_streams SET generation=?, epoch=?, closed_epochs=?, sequence=?, phase=?, part=?, observed_at=?, clock_ahead=?, unreadable=?, received_at=? WHERE id=?",
			{stream.generation, stream.epoch, stream.closed.dump(), stream.sequence, stream.phase, stream.part, stream.observed_at, stream.clock_ahead ? 1 : 0, stream.unreadable, now, stream.id});
	}
	//新しい epoch は、取り直しの頭からだけ始まる
	void open(bool known) {
		if (known) {
			stream.closed.push_back(stream.epoch);
			while (stream.closed.size() > kKeptEpochs) stream.closed.erase(0);
			tx.exec("DELETE FROM state_mirror_receipts WHERE stream=?", {stream.id});
		} else {
			tx.exec("INSERT INTO state_mirror_streams (environment_id, worker_id, source, generation, epoch, closed_epochs, sequence, phase, part, clock_ahead, unreadable, received_at) VALUES (?,?,?,?,?,'[]',0,?,0,0,0,?)",
				{envelope.environment_id, envelope.worker_id, envelope.source, envelope.generation, envelope.epoch, kSyncing, now});
			(void)find();
		}
		stream.epoch = envelope.epoch;
		stream.sequence = 0;
		if (stream.phase != kConflict) stream.phase = kSyncing;
		stream.part = 0;
	}
	Json lose(const char* phase, const char* reason) {
		//食い違いは、取り直しが済むまで消さない
		if (stream.phase != kConflict) stream.phase = phase;
		stream.part = 0;
		event(reason, "at " + std::to_string(stream.sequence) + ", got " + std::to_string(envelope.sequence));
		save();
		return answer(false, stream.sequence, true, reason);
	}

	void put(const char* table, const Item& item) const {
		tx.exec(std::string("INSERT OR REPLACE INTO ") + table + " (stream, subject, subject_version, revision, body, received_at) VALUES (?,?,?,?,?,?)",
			{stream.id, item.subject, org::or_null(item.subject_version), item.revision, item.body.dump(), now});
	}
	//取り直し。途中で切れたら、前の写しのまま
	bool stage() {
		if (envelope.part == 1) tx.exec("DELETE FROM state_mirror_staging WHERE stream=?", {stream.id});
		else if (envelope.part != stream.part + 1) return false;
		for (const auto& item : envelope.items) put("state_mirror_staging", item);
		stream.part = envelope.part;
		if (!envelope.last) {
			if (stream.phase != kConflict) stream.phase = kSyncing;
			return true;
		}
		tx.exec("UPDATE state_mirror_items SET removed_at=? WHERE stream=? AND removed_at IS NULL AND subject NOT IN (SELECT subject FROM state_mirror_staging WHERE stream=?)", {now, stream.id, stream.id});
		tx.exec("INSERT OR REPLACE INTO state_mirror_items (stream, subject, subject_version, revision, body, received_at) SELECT stream, subject, subject_version, revision, body, received_at "
				"FROM state_mirror_staging WHERE stream=?",
			{stream.id});
		tx.exec("DELETE FROM state_mirror_staging WHERE stream=?", {stream.id});
		stream.part = 0;
		stream.phase = kCurrent;
		return true;
	}
	void change() const {
		for (const auto& item : envelope.items) {
			const auto known = tx.first("SELECT revision FROM state_mirror_items WHERE stream=? AND subject=?", {stream.id, item.subject});
			//同じ版は当てる。正本の決まりが変わると、版が同じまま中身が変わる
			if (known && item.revision < text(*known, "revision")) continue;
			if (item.removed) tx.exec("UPDATE state_mirror_items SET removed_at=? WHERE stream=? AND subject=?", {now, stream.id, item.subject});
			else put("state_mirror_items", item);
		}
	}
	//つながって受けた時だけ進める。届いた時刻や、送り直しでは延ばさない
	void observe() {
		if (stream.phase != kCurrent) return;
		stream.clock_ahead = envelope.observed_at > now + kClockSlackMs;
		if (stream.clock_ahead) return;
		if (stream.observed_at.is_null() || stream.observed_at.get<std::int64_t>() < envelope.observed_at) stream.observed_at = envelope.observed_at;
	}

	Json run() {
		const bool known = find();
		if (known && envelope.generation < stream.generation) return answer(false, stream.sequence, false, "stale_generation");
		if (!known || envelope.epoch != stream.epoch) {
			if (known && std::ranges::find(stream.closed, Json(envelope.epoch)) != stream.closed.end()) return answer(false, stream.sequence, false, "old_epoch");
			if (envelope.kind != EnvelopeKind::Snapshot || envelope.sequence != 1 || envelope.part != 1) return answer(false, 0, true, "unknown_epoch");
			open(known);
		}
		stream.generation = envelope.generation;
		if (envelope.sequence <= stream.sequence) {
			const auto before = tx.first("SELECT digest FROM state_mirror_receipts WHERE stream=? AND sequence=?", {stream.id, envelope.sequence});
			if (before && text(*before, "digest") != digest) return lose(kConflict, "conflict");
			return answer(true, stream.sequence, stream.phase != kCurrent && stream.part == 0);
		}
		if (envelope.sequence > stream.sequence + 1) return lose(kSyncing, "gap");
		if (envelope.kind == EnvelopeKind::Snapshot) {
			if (!stage()) return lose(kSyncing, "broken_snapshot");
		} else {
			if (stream.part != 0) return lose(kSyncing, "broken_snapshot");
			change();
		}
		stream.sequence = envelope.sequence;
		stream.unreadable = envelope.unreadable;
		observe();
		save();
		tx.exec("INSERT INTO state_mirror_receipts (stream, sequence, digest) VALUES (?,?,?)", {stream.id, envelope.sequence, digest});
		tx.exec("DELETE FROM state_mirror_receipts WHERE stream=? AND sequence<=?", {stream.id, envelope.sequence - kKeptReceipts});
		tx.exec("DELETE FROM state_mirror_items WHERE removed_at<?", {now - kKeepRemovedMs});
		tx.exec("DELETE FROM state_mirror_events WHERE at<?", {now - kKeepEventsMs});
		return answer(true, stream.sequence, stream.phase != kCurrent && stream.part == 0);
	}
};

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "state_mirror_streams",
		"CREATE TABLE state_mirror_streams (id INTEGER PRIMARY KEY, environment_id TEXT NOT NULL, worker_id TEXT NOT NULL, source TEXT NOT NULL, generation INTEGER NOT NULL, epoch TEXT NOT NULL, "
		"closed_epochs TEXT NOT NULL, sequence INTEGER NOT NULL, phase TEXT NOT NULL, part INTEGER NOT NULL, observed_at INTEGER, clock_ahead INTEGER NOT NULL, unreadable INTEGER NOT NULL, "
		"received_at INTEGER NOT NULL, UNIQUE (environment_id, worker_id, source))");
	org::ensure_table(db, "state_mirror_receipts", "CREATE TABLE state_mirror_receipts (stream INTEGER NOT NULL, sequence INTEGER NOT NULL, digest TEXT NOT NULL, PRIMARY KEY (stream, sequence))");
	org::ensure_table(db, "state_mirror_items",
		"CREATE TABLE state_mirror_items (stream INTEGER NOT NULL, subject TEXT NOT NULL, subject_version TEXT, revision TEXT NOT NULL, body TEXT NOT NULL, received_at INTEGER NOT NULL, "
		"removed_at INTEGER, PRIMARY KEY (stream, subject))");
	org::ensure_table(db, "state_mirror_staging",
		"CREATE TABLE state_mirror_staging (stream INTEGER NOT NULL, subject TEXT NOT NULL, subject_version TEXT, revision TEXT NOT NULL, body TEXT NOT NULL, received_at INTEGER NOT NULL, "
		"PRIMARY KEY (stream, subject))");
	org::ensure_table(db, "state_mirror_events",
		"CREATE TABLE state_mirror_events (id INTEGER PRIMARY KEY AUTOINCREMENT, stream INTEGER NOT NULL, at INTEGER NOT NULL, kind TEXT NOT NULL, detail TEXT NOT NULL);"
		"CREATE INDEX idx_state_mirror_events_at ON state_mirror_events(at)");
}

Mirror::Mirror(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms)
	: store_((ensure_schema(db), std::move(db)), integers()), now_ms_(std::move(now_ms)) {}

Json Mirror::receive(const Sender& sender, std::string_view text) {
	const auto parsed = parse_envelope(text);
	if (!parsed.value) {
		auto out = answer(false, 0, false, "invalid");
		out["detail"] = parsed.error;
		return out;
	}
	const auto& envelope = *parsed.value;
	if (envelope.environment_id != sender.environment_id || envelope.worker_id != sender.worker_id || envelope.generation != sender.generation) return answer(false, 0, false, "identity");
	const auto now = now_ms_();
	return store_.write([&](org::Tx& tx) { return Receiving{tx, now, envelope, lapilli::crypto::sha256_hex(text), {}}.run(); });
}

Json Mirror::view() {
	const auto now = now_ms_();
	return store_.read([&](org::Tx& tx) {
		Json out = Json::array();
		for (const auto& row : tx.query("SELECT * FROM state_mirror_streams ORDER BY environment_id, worker_id, source")) {
			const auto& observed = row.at("observed_at");
			Json items = Json::array();
			for (const auto& item : tx.query("SELECT * FROM state_mirror_items WHERE stream=? AND removed_at IS NULL ORDER BY subject", {number(row, "id")})) {
				items.push_back(Json{{"subject", text(item, "subject")}, {"subjectVersion", item.at("subject_version")}, {"revision", text(item, "revision")}, {"body", Json::parse(text(item, "body"))}});
			}
			out.push_back(Json{{"environmentId", text(row, "environment_id")}, {"workerId", text(row, "worker_id")}, {"source", text(row, "source")}, {"collection", text(row, "phase")},
				{"stale", observed.is_null() || now - observed.get<std::int64_t>() > kFreshMs}, {"clockAhead", number(row, "clock_ahead") == 1}, {"observedAt", time_json(observed)},
				{"receivedAt", time_json(row.at("received_at"))}, {"unreadable", number(row, "unreadable")}, {"items", std::move(items)}});
		}
		return out;
	});
}

} // namespace concordia::state_mirror
