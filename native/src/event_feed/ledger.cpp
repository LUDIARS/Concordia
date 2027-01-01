// Domain: event-feed
// @spec 出来事の一覧 / 4. 台帳
#include "event_feed/ledger.hpp"

#include "event_feed/turn.hpp"
#include "nexus/secret_shapes.hpp"
#include "shared/text.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

namespace concordia::event_feed {

namespace {

constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr std::int64_t kSweepRows = 2000;
constexpr std::size_t kMaxTitle = 200;

constexpr const char* kFeed = R"(CREATE TABLE event_feed (
	seq INTEGER PRIMARY KEY AUTOINCREMENT, event_key TEXT NOT NULL UNIQUE, kind TEXT NOT NULL, origin TEXT NOT NULL, at INTEGER NOT NULL, exact INTEGER NOT NULL,
	site_id TEXT, project TEXT, subject TEXT NOT NULL, detail TEXT NOT NULL
);
CREATE INDEX idx_event_feed_at ON event_feed(at))";
constexpr const char* kMarks = "CREATE TABLE event_feed_marks (name TEXT PRIMARY KEY, value TEXT NOT NULL, touched_at INTEGER NOT NULL) WITHOUT ROWID";

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	ensure_schema(db);
	return db;
}

std::vector<std::string> integers() {
	return {"seq", "at", "exact", "touched_at", "n", "data_version", "created_at", "updated_at", "raised_at", "closed_at", "discarded_at", "occurred_at", "row_id", "number", "merged_at", "lap", "turn"};
}

std::optional<std::int64_t> whole(std::string_view text) {
	std::int64_t out = 0;
	const auto read = std::from_chars(text.data(), text.data() + text.size(), out);
	return read.ec == std::errc() && read.ptr == text.data() + text.size() && !text.empty() ? std::optional(out) : std::nullopt;
}

//?,?,? を足し、値を並べる
std::string holders(std::vector<Json>& params, const std::vector<std::string>& values) {
	std::string out;
	for (const auto& value : values) {
		out += out.empty() ? "?" : ",?";
		params.emplace_back(value);
	}
	return out;
}

//見せてよい行だけの条件。どの行も、ここを通った物しか読まない
std::string visible(const Audience& audience, bool has_cards, std::vector<Json>& params) {
	std::vector<std::string> open, by_site;
	bool cards = false;
	for (const auto& rule : origin_rules()) {
		if (!audience.origins.contains(rule.origin)) continue;
		if (rule.reach == Reach::card_owner) cards = has_cards;
		else (rule.reach == Reach::own_site && audience.sites ? by_site : open).emplace_back(rule.name);
	}
	std::string out = "0";
	if (!open.empty()) out += " OR e.origin IN (" + holders(params, open) + ")";
	if (!by_site.empty() && !audience.sites->empty()) {
		out += " OR (e.origin IN (" + holders(params, by_site) + ")";
		out += " AND e.site_id IN (" + holders(params, *audience.sites) + "))";
	}
	if (cards) {
		//持ち主は後から変わるので、今のカードの行で決める (hub::can_see と同じ)
		out += " OR (e.origin='cards' AND c.id IS NOT NULL";
		if (!audience.viewer.is_admin) {
			out += " AND (c.owner_user_id IS NULL OR c.owner_user_id=?)";
			params.emplace_back(audience.viewer.user_id ? Json(*audience.viewer.user_id) : Json(nullptr));
		}
		out += ")";
	}
	return "(" + out + ")";
}

Row row_from(const Json& row) {
	Row out;
	out.seq = row.at("seq").get<std::int64_t>();
	const auto text = [&](const char* column) { return org::text_of(row, column); };
	const auto* rule = find_rule(text("origin").value_or(""));
	out.event = {.key = {}, .kind = text("kind").value_or(""), .origin = rule != nullptr ? rule->origin : Origin::nexus, .at = row.at("at").get<std::int64_t>(), .exact = row.at("exact") == 1, .site = text("site_id"),
		.project = text("project"), .subject = text("subject").value_or(""), .detail = lapilli::json::try_parse(text("detail").value_or("{}")).value_or(Json::object())};
	if (const auto summary = text("card_summary")) {
		out.title = shared::clip_text(*summary, kMaxTitle);
		out.event.project = text("card_project");
		out.card_kind = text("card_kind");
	}
	return out;
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "event_feed", kFeed);
	org::ensure_table(db, "event_feed_marks", kMarks);
}

// ---- 1 つの取引の中 ----

bool Turn::add(Event event) const {
	if (event.at > now) {
		event.at = now;
		event.exact = false;	//先の時刻は信じない
	}
	if (event.at < cutoff) return false;
	return tx.exec("INSERT INTO event_feed (event_key, kind, origin, at, exact, site_id, project, subject, detail) VALUES (?,?,?,?,?,?,?,?,?) ON CONFLICT(event_key) DO NOTHING",
			   {event.key, event.kind, std::string(rule_of(event.origin).name), event.at, event.exact ? 1 : 0, org::or_null(event.site), event.project && !event.project->empty() ? Json(*event.project) : Json(nullptr), event.subject,
				   lapilli::json::stringify(event.detail)}) > 0;
}

std::optional<Turn::Mark> Turn::mark(const std::string& name) const {
	const auto row = tx.first("SELECT value, touched_at FROM event_feed_marks WHERE name=?", {name});
	return row ? std::optional(Mark{row->at("value").get<std::string>(), row->at("touched_at").get<std::int64_t>()}) : std::nullopt;
}

std::optional<std::int64_t> Turn::number(const std::string& name) const {
	const auto kept = mark(name);
	return kept ? whole(kept->value) : std::nullopt;
}

std::vector<std::pair<std::string, Turn::Mark>> Turn::marks(const std::string& prefix) const {
	std::vector<std::pair<std::string, Mark>> out;
	for (const auto& row : tx.query("SELECT name, value, touched_at FROM event_feed_marks WHERE substr(name, 1, length(?))=?", {prefix, prefix})) {
		out.emplace_back(row.at("name").get<std::string>().substr(prefix.size()), Mark{row.at("value").get<std::string>(), row.at("touched_at").get<std::int64_t>()});
	}
	return out;
}

void Turn::set(const std::string& name, const std::string& value) const {
	tx.exec("INSERT INTO event_feed_marks (name, value, touched_at) VALUES (?,?,?) ON CONFLICT(name) DO UPDATE SET value=excluded.value, touched_at=excluded.touched_at", {name, value, now});
}

void Turn::drop(const std::string& name) const { tx.exec("DELETE FROM event_feed_marks WHERE name=?", {name}); }

std::int64_t Turn::largest(const std::string& table, const std::string& column, const std::string& where, const std::vector<Json>& params) const {
	return tx.first("SELECT COALESCE(MAX(" + column + "), 0) AS n FROM " + table + " WHERE " + where, params)->at("n").get<std::int64_t>();
}

std::optional<std::string> plain_word(const std::optional<std::string>& value) {
	if (!value || value->empty() || value->size() > 64 || (*value)[0] < 'a' || (*value)[0] > 'z') return std::nullopt;
	return value->find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos ? value : std::nullopt;
}

std::string repository_name(const std::string& repository) {
	const auto slash = repository.find_last_of('/');
	return slash == std::string::npos ? repository : repository.substr(slash + 1);
}

std::optional<std::string> safe_title(const std::string& title) {
	if (title.empty() || nexus::find_secret_shape(title)) return std::nullopt;
	return shared::clip_text(title, kMaxTitle);
}

// ---- 印 ----

std::string Cursor::text() const { return std::to_string(born) + "-" + std::to_string(seq); }

std::optional<Cursor> parse_cursor(std::string_view text) {
	const auto dash = text.find('-');
	if (dash == std::string_view::npos) return std::nullopt;
	const auto born = whole(text.substr(0, dash));
	const auto seq = whole(text.substr(dash + 1));
	if (!born || !seq || *born < 0 || *seq < 0) return std::nullopt;
	return Cursor{*born, *seq};
}

// ---- 台帳 ----

Ledger::Ledger(lapilli::sqlite::Database db, Options options, std::int64_t now_ms) : options_(options), store_(with_schema(std::move(db)), integers()) {
	turn(now_ms, [&](Turn& turn) {
		const auto kept = turn.number("born");
		born_ = kept.value_or(now_ms);
		if (!kept) turn.set("born", std::to_string(born_));
	});
}

void Ledger::turn(std::int64_t now_ms, const std::function<void(Turn&)>& run) {
	(void)store_.write([&](org::Tx& tx) {
		Turn turn{tx, now_ms, born_, now_ms - options_.keep_days * kDayMs};
		//件数の上限で消した所より前へは戻らない (元の台帳に残っている物を、また写さない)
		turn.cutoff = std::max(turn.cutoff, turn.number("floor").value_or(-1) + 1);
		run(turn);
		return true;
	});
}

bool Ledger::moved() {
	const auto version = store_.read([](org::Tx& tx) { return tx.first("PRAGMA data_version")->at("data_version").get<std::int64_t>(); });
	return std::exchange(version_, version) != version;
}

void Ledger::follow(const Follower& follower, std::int64_t now_ms) { turn(now_ms, follower.run); }

Page Ledger::read(const Audience& audience, const std::optional<Cursor>& after, std::int64_t limit, std::int64_t now_ms) {
	return store_.read([&](org::Tx& tx) {
		const bool has_cards = tx.has_table("control_cards");
		const std::string from = std::string("SELECT e.seq, e.kind, e.origin, e.at, e.exact, e.site_id, e.project, e.subject, e.detail") +
			(has_cards ? ", c.summary AS card_summary, c.project AS card_project, c.card_kind FROM event_feed e LEFT JOIN control_cards c ON e.origin='cards' AND c.id=e.subject" : " FROM event_feed e") + " WHERE ";
		const auto one = [&](const std::string& sql) { return tx.first(sql)->at("n").get<std::int64_t>(); };
		//消した所まで。ここより前の印からは続けられない
		const auto pruned = one("SELECT COALESCE(MAX(CAST(value AS INTEGER)), 0) AS n FROM event_feed_marks WHERE name='pruned'");
		const auto last = one("SELECT COALESCE(MAX(seq), 0) AS n FROM event_feed");
		Page out;
		out.continued = !after || (after->born == born_ && after->seq >= pruned && after->seq <= std::max(last, pruned));
		const bool onward = after && out.continued;
		std::vector<Json> params;
		auto where = visible(audience, has_cards, params);
		//フックの記録は、元の記録が消える時刻を過ぎたら見せない (掃除を待たない)
		where += " AND e.at>=? AND (e.origin<>'hooks' OR e.at>=?)";
		params.emplace_back(now_ms - options_.keep_days * kDayMs);
		params.emplace_back(now_ms - std::min(options_.keep_days, options_.hook_keep_days) * kDayMs);
		if (onward) {
			where += " AND e.seq>?";
			params.emplace_back(after->seq);
		}
		params.emplace_back(limit + 1);
		auto rows = tx.query(from + where + " ORDER BY e.seq " + (onward ? "ASC" : "DESC") + " LIMIT ?", params);
		const bool left = static_cast<std::int64_t>(rows.size()) > limit;
		if (left) rows.pop_back();
		out.more = onward && left;
		out.cursor = {born_, std::max(onward ? after->seq : 0, pruned)};
		for (const auto& row : rows) {
			out.rows.push_back(row_from(row));
			out.cursor.seq = std::max(out.cursor.seq, out.rows.back().seq);
		}
		std::ranges::sort(out.rows, [](const Row& a, const Row& b) { return std::pair(a.event.at, a.seq) > std::pair(b.event.at, b.seq); });
		return out;
	});
}

std::int64_t Ledger::sweep(std::int64_t now_ms) {
	const auto hook_cutoff = now_ms - std::min(options_.keep_days, options_.hook_keep_days) * kDayMs;
	std::int64_t removed = 0;
	//1 回の書き込みを短く保つ (ほかの書き手を待たせない)
	for (std::int64_t chunk = kSweepRows; chunk == kSweepRows;) {
		turn(now_ms, [&](Turn& turn) {
			const auto over = turn.largest("event_feed", "seq") - options_.max_rows;
			const auto rows = turn.tx.query("SELECT seq, at FROM event_feed WHERE at<? OR (origin='hooks' AND at<?) OR seq<=? ORDER BY seq LIMIT ?", {turn.cutoff, hook_cutoff, over, kSweepRows});
			chunk = static_cast<std::int64_t>(rows.size());
			if (chunk == 0) return;
			auto floor = turn.cutoff - 1;
			for (const auto& row : rows) {
				const auto seq = row.at("seq").get<std::int64_t>();
				if (seq <= over) floor = std::max(floor, row.at("at").get<std::int64_t>());
				turn.tx.exec("DELETE FROM event_feed WHERE seq=?", {seq});
			}
			if (floor >= turn.cutoff) turn.set("floor", std::to_string(floor));
			turn.set("pruned", std::to_string(std::max(turn.number("pruned").value_or(0), rows.back().at("seq").get<std::int64_t>())));
		});
		removed += chunk;
	}
	//もう届かない走行の印。届いている走行の印は、1 時間ごとに新しくなる
	turn(now_ms, [&](Turn& turn) { turn.tx.exec("DELETE FROM event_feed_marks WHERE substr(name, 1, 4)='run:' AND touched_at<?", {now_ms - options_.keep_days * kDayMs}); });
	return removed;
}

} // namespace concordia::event_feed
