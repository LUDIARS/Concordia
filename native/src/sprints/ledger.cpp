// Domain: sprint-dialogues
#include "sprints/ledger.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <set>

namespace concordia::sprints {

namespace {

constexpr std::int64_t kRetryMs = 60000;
constexpr std::size_t kIdLength = 24;
constexpr long long kMaxError = 2000;
const std::vector<std::string> kIntegers = {"thread_intent", "card_intent", "delivered_revision", "next_attempt_at", "delivered", "intent", "revision", "expires_at"};

Dialogue to_dialogue(const Json& row) {
	return {row.at("id").get<std::string>(), lapilli::json::parse(row.at("projection").get<std::string>()), row.at("delivery_status").get<std::string>(),
		org::text_of(row, "last_error"), org::text_of(row, "thread_id"), org::text_of(row, "guild_id"), row.at("thread_intent") != 0, org::text_of(row, "card_id"),
		row.at("delivered_revision").get<std::int64_t>()};
}

EventRecord to_event(const Json& row) {
	const auto acknowledged = org::text_of(row, "acknowledgement");
	return {lapilli::json::parse(row.at("event").get<std::string>()), acknowledged ? std::optional(lapilli::json::parse(*acknowledged)) : std::nullopt};
}

//タスクの重なりを除き、JS の並びで揃えた文
std::string canonical(const Json& projection) {
	auto out = projection;
	std::set<std::string, lapilli::text::JsLess> ids;
	for (const auto& id : projection.at("taskIds")) ids.insert(id.get<std::string>());
	out["taskIds"] = std::vector<std::string>(ids.begin(), ids.end());
	return lapilli::json::stringify(out);
}

std::optional<Dialogue> find_in(org::Tx& tx, const char* column, const std::string& value) {
	const auto row = tx.first(std::string("SELECT * FROM sprint_dialogues WHERE ") + column + " = ?", {value}, kIntegers);
	return row ? std::optional(to_dialogue(*row)) : std::nullopt;
}

std::optional<EventRecord> event_in(org::Tx& tx, const std::string& id) {
	const auto row = tx.first("SELECT * FROM sprint_dialogue_events WHERE id = ?", {id});
	return row ? std::optional(to_event(*row)) : std::nullopt;
}

EventRecord add_event(org::Tx& tx, const Dialogue& dialogue, const Json& event) {
	const auto id = event.at("eventId").get<std::string>();
	if (auto old = event_in(tx, id)) {
		if (lapilli::json::stringify(old->event) != lapilli::json::stringify(event)) throw DialogueConflict("応答IDの内容が一致しません。");
		return *old;
	}
	tx.exec("INSERT INTO sprint_dialogue_events (id, dialogue_id, event) VALUES (?, ?, ?)", {id, dialogue.id, lapilli::json::stringify(event)});
	return {event, std::nullopt};
}

const char* table_of(Outbox box) { return box == Outbox::notices ? "sprint_dialogue_notices" : "sprint_dialogue_events"; }

} // namespace

Json receipt(const Dialogue& dialogue) {
	const auto url = dialogue.thread_id && dialogue.guild_id ? Json("https://discord.com/channels/" + *dialogue.guild_id + "/" + *dialogue.thread_id) : Json(nullptr);
	return Json{{"dialogueKey", dialogue.projection.at("dialogueKey")}, {"revision", dialogue.revision()}, {"deliveryStatus", dialogue.delivery_status},
		{"lastError", org::or_null(dialogue.last_error)}, {"threadUrl", url}};
}

void assert_human_choice(const Dialogue& dialogue, std::int64_t revision, const std::string& channel_id, const std::string& guild_id) {
	if (dialogue.flag("closed") || dialogue.revision() != revision || dialogue.delivered_revision != revision || !dialogue.card_id || dialogue.thread_id != channel_id ||
		dialogue.guild_id != guild_id) {
		throw DialogueConflict("古い確認または別のスレッドです。最新カードから回答してください。");
	}
}

void ensure_schema(lapilli::sqlite::Database& db) {
	db.exec("CREATE TABLE IF NOT EXISTS sprint_dialogues (id TEXT PRIMARY KEY, dialogue_key TEXT NOT NULL UNIQUE, projection TEXT NOT NULL,"
			"delivery_status TEXT NOT NULL DEFAULT 'pending', last_error TEXT,thread_id TEXT, guild_id TEXT, thread_intent INTEGER NOT NULL DEFAULT 0,"
			"card_id TEXT, card_intent INTEGER NOT NULL DEFAULT 0, delivered_revision INTEGER NOT NULL DEFAULT 0,next_attempt_at INTEGER NOT NULL DEFAULT 0);"
			"CREATE TABLE IF NOT EXISTS sprint_dialogue_events (id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, event TEXT NOT NULL, acknowledgement TEXT,"
			"delivered INTEGER NOT NULL DEFAULT 0, intent INTEGER NOT NULL DEFAULT 0);"
			"CREATE TABLE IF NOT EXISTS sprint_dialogue_surfaces (guild_id TEXT PRIMARY KEY, forum_id TEXT, intent INTEGER NOT NULL DEFAULT 0,"
			"next_attempt_at INTEGER NOT NULL DEFAULT 0);"
			"CREATE TABLE IF NOT EXISTS sprint_dialogue_notices (id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, projection TEXT NOT NULL,"
			"delivered INTEGER NOT NULL DEFAULT 0, intent INTEGER NOT NULL DEFAULT 0);"
			"CREATE TABLE IF NOT EXISTS sprint_dialogue_choices (id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, user_id TEXT NOT NULL, guild_id TEXT NOT NULL,"
			"thread_id TEXT NOT NULL, revision INTEGER NOT NULL, action TEXT NOT NULL, expires_at INTEGER NOT NULL,event_id TEXT)");
}

std::int64_t Ledger::exec(const std::string& sql, const std::vector<Json>& params) {
	return store_.write([&](org::Tx& tx) { return tx.exec(sql, params); });
}

std::vector<Dialogue> Ledger::query(const std::string& where, const std::vector<Json>& params) {
	std::vector<Dialogue> out;
	for (const auto& row : store_.read([&](org::Tx& tx) { return tx.query("SELECT * FROM sprint_dialogues " + where, params, kIntegers); })) out.push_back(to_dialogue(row));
	return out;
}

std::optional<Dialogue> Ledger::find(const std::string& key) {
	return store_.read([&](org::Tx& tx) { return find_in(tx, "dialogue_key", key); });
}

std::optional<Dialogue> Ledger::by_id(const std::string& id) {
	return store_.read([&](org::Tx& tx) { return find_in(tx, "id", id); });
}

std::vector<Dialogue> Ledger::list() { return query("ORDER BY rowid", {}); }

std::vector<Dialogue> Ledger::pending() {
	return query("WHERE delivery_status != 'delivered' AND next_attempt_at <= ? ORDER BY rowid LIMIT 50", {now_ms_()});
}

Dialogue Ledger::publish(const Json& input) {
	const auto key = input.at("dialogueKey").get<std::string>();
	const auto revision = input.at("revision").get<std::int64_t>();
	const auto value = canonical(input);
	return store_.write([&](org::Tx& tx) {
		const auto existing = find_in(tx, "dialogue_key", key);
		if (existing && (revision < existing->revision() || (revision == existing->revision() && value != canonical(existing->projection)))) {
			throw DialogueConflict("提示内容が更新されています。最新の版を確認してください。");
		}
		if (existing && existing->revision() == revision) return *existing;
		const auto id = lapilli::crypto::sha256_hex(key).substr(0, kIdLength);
		tx.exec("INSERT INTO sprint_dialogues (id, dialogue_key, projection) VALUES (?, ?, ?) "
				"ON CONFLICT(dialogue_key) DO UPDATE SET projection = excluded.projection, delivery_status = 'pending', last_error = NULL", {id, key, value});
		const auto moved = [&](const char* name) { return existing->projection.at(name) != input.at(name); };
		if (!existing || moved("phase") || moved("held") || moved("closed")) {
			tx.exec("INSERT INTO sprint_dialogue_notices (id, dialogue_id, projection) VALUES (?, ?, ?)", {id + ":" + std::to_string(revision), id, value});
		}
		return *find_in(tx, "dialogue_key", key);
	});
}

Surface Ledger::surface(const std::string& guild_id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT forum_id, intent FROM sprint_dialogue_surfaces WHERE guild_id = ?", {guild_id}, kIntegers); });
	return row ? Surface{org::text_of(*row, "forum_id"), row->at("intent") != 0} : Surface{};
}

bool Ledger::claim_forum(const std::string& guild_id) {
	return exec("INSERT INTO sprint_dialogue_surfaces (guild_id, intent) VALUES (?, 1) ON CONFLICT(guild_id) DO UPDATE SET intent = 1 "
				"WHERE sprint_dialogue_surfaces.intent = 0 AND sprint_dialogue_surfaces.forum_id IS NULL AND sprint_dialogue_surfaces.next_attempt_at <= ?",
			   {guild_id, now_ms_()}) == 1;
}

void Ledger::forum_rejected(const std::string& guild_id) {
	exec("UPDATE sprint_dialogue_surfaces SET intent = 0, next_attempt_at = ? WHERE guild_id = ? AND forum_id IS NULL", {now_ms_() + kRetryMs, guild_id});
}

void Ledger::save_forum(const std::string& guild_id, const std::string& forum_id) {
	exec("INSERT INTO sprint_dialogue_surfaces (guild_id, forum_id, intent) VALUES (?, ?, 1) ON CONFLICT(guild_id) DO UPDATE SET forum_id = excluded.forum_id",
		{guild_id, forum_id});
}

bool Ledger::claim_thread(const std::string& id) {
	return exec("UPDATE sprint_dialogues SET thread_intent = 1, delivery_status = 'unknown' WHERE id = ? AND thread_intent = 0 AND thread_id IS NULL", {id}) == 1;
}

void Ledger::thread_rejected(const std::string& id) { exec("UPDATE sprint_dialogues SET thread_intent = 0 WHERE id = ? AND thread_id IS NULL", {id}); }

void Ledger::save_thread(const std::string& id, const std::string& guild_id, const std::string& thread_id) {
	exec("UPDATE sprint_dialogues SET guild_id = ?, thread_id = ? WHERE id = ?", {guild_id, thread_id, id});
}

void Ledger::save_card(const std::string& id, std::int64_t revision, const std::string& message_id) {
	exec("UPDATE sprint_dialogues SET card_id = ?, delivered_revision = ?, "
		 "delivery_status = CASE WHEN json_extract(projection, '$.revision') = ? THEN 'delivered' ELSE 'pending' END, last_error = NULL WHERE id = ?",
		{message_id, revision, revision, id});
}

void Ledger::delivery_error(const std::string& id, const std::string& status, const std::string& error) {
	exec("UPDATE sprint_dialogues SET delivery_status = ?, last_error = ?, next_attempt_at = ? WHERE id = ?",
		{status, lapilli::text::js_slice(error, 0, kMaxError), now_ms_() + kRetryMs, id});
}

bool Ledger::delivery_ready(const std::string& id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT next_attempt_at FROM sprint_dialogues WHERE id = ?", {id}, kIntegers); });
	return row && row->at("next_attempt_at").get<std::int64_t>() <= now_ms_();
}

std::vector<PhaseNotice> Ledger::notices() {
	std::vector<PhaseNotice> out;
	for (const auto& row : store_.read([](org::Tx& tx) { return tx.query("SELECT * FROM sprint_dialogue_notices WHERE delivered = 0 ORDER BY rowid LIMIT 50", {}, kIntegers); })) {
		out.push_back({row.at("id").get<std::string>(), row.at("dialogue_id").get<std::string>(), lapilli::json::parse(row.at("projection").get<std::string>())});
	}
	return out;
}

std::vector<EventRecord> Ledger::results() {
	std::vector<EventRecord> out;
	for (const auto& row : store_.read([](org::Tx& tx) {
			 return tx.query("SELECT * FROM sprint_dialogue_events WHERE acknowledgement IS NOT NULL AND delivered = 0 ORDER BY rowid LIMIT 50", {}, kIntegers);
		 })) {
		out.push_back(to_event(row));
	}
	return out;
}

bool Ledger::claim(Outbox box, const std::string& id) { return exec(std::string("UPDATE ") + table_of(box) + " SET intent = 1 WHERE id = ? AND intent = 0", {id}) == 1; }
void Ledger::delivered(Outbox box, const std::string& id) { exec(std::string("UPDATE ") + table_of(box) + " SET delivered = 1 WHERE id = ?", {id}); }
void Ledger::rejected(Outbox box, const std::string& id) { exec(std::string("UPDATE ") + table_of(box) + " SET intent = 0 WHERE id = ? AND delivered = 0", {id}); }

void Ledger::issue_choice(const Choice& choice) {
	store_.write([&](org::Tx& tx) {
		const auto dialogue = find_in(tx, "id", choice.dialogue_id);
		if (!dialogue || dialogue->flag("closed") || dialogue->revision() != choice.revision) throw DialogueConflict("終了済みまたは更新済みのスプリントには回答できません。");
		return tx.exec("INSERT INTO sprint_dialogue_choices (id, dialogue_id, user_id, guild_id, thread_id, revision, action, expires_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
			{choice.id, choice.dialogue_id, choice.user_id, choice.guild_id, choice.thread_id, choice.revision, choice.action, choice.expires_at});
	});
}

EventRecord Ledger::consume_choice(const std::string& choice_id, const ChoiceAnswer& answer) {
	const auto now = now_ms_();
	return store_.write([&](org::Tx& tx) {
		const auto choice = tx.first("SELECT * FROM sprint_dialogue_choices WHERE id = ?", {choice_id}, kIntegers);
		if (!choice || choice->at("user_id") != answer.user_id || choice->at("guild_id") != answer.guild_id || choice->at("thread_id") != answer.thread_id ||
			choice->at("expires_at").get<std::int64_t>() < now) {
			throw DialogueConflict("回答の本人・対象または有効期限を確認できません。最新カードから回答してください。");
		}
		if (const auto used = org::text_of(*choice, "event_id")) {
			if (*used != answer.event_id) throw DialogueConflict("この回答は既に受け付けました。");
			return *event_in(tx, *used);
		}
		const auto dialogue = find_in(tx, "id", choice->at("dialogue_id").get<std::string>());
		if (!dialogue || dialogue->flag("closed") || dialogue->revision() != choice->at("revision")) {
			throw DialogueConflict("終了済みまたは提示内容が更新されています。最新カードから回答してください。");
		}
		const auto& p = dialogue->projection;
		const auto& known = p.at("taskIds");
		for (const auto& id : answer.task_ids) {
			if (std::find(known.begin(), known.end(), Json(id)) == known.end()) throw DialogueConflict("対象タスクが現在のスプリントにありません。");
		}
		if (choice->at("action") == "reject" && p.at("phase") != "planning" && answer.task_ids.empty()) throw DialogueConflict("差し戻し対象のタスクIDが必要です。");
		const Json event{{"eventId", answer.event_id}, {"dialogueKey", p.at("dialogueKey")}, {"teamId", p.at("teamId")}, {"sprintId", p.at("sprintId")},
			{"revision", choice->at("revision")}, {"sourceFingerprint", p.at("sourceFingerprint")}, {"action", choice->at("action")}, {"reason", answer.reason},
			{"taskIds", answer.task_ids}, {"actor", Json{{"discordUserId", answer.user_id}, {"discordGuildId", answer.guild_id}}}, {"occurredAt", shared::format_iso_ms(now)}};
		const auto record = add_event(tx, *dialogue, event);
		tx.exec("UPDATE sprint_dialogue_choices SET event_id = ? WHERE id = ?", {answer.event_id, choice_id});
		return record;
	});
}

std::optional<EventRecord> Ledger::event(const std::string& id) {
	return store_.read([&](org::Tx& tx) { return event_in(tx, id); });
}

std::vector<Json> Ledger::pending_events(std::int64_t limit) {
	std::vector<Json> out;
	for (const auto& row : store_.read([&](org::Tx& tx) { return tx.query("SELECT * FROM sprint_dialogue_events WHERE acknowledgement IS NULL ORDER BY rowid LIMIT ?", {limit}); })) {
		out.push_back(to_event(row).event);
	}
	return out;
}

void Ledger::acknowledge(const std::string& id, const Json& acknowledgement) {
	const auto value = lapilli::json::stringify(acknowledgement);
	store_.write([&](org::Tx& tx) {
		const auto existing = event_in(tx, id);
		if (!existing) throw DialogueConflict("応答が見つかりません。");
		if (existing->acknowledgement && lapilli::json::stringify(*existing->acknowledgement) != value) throw DialogueConflict("反映結果が既存記録と一致しません。");
		return tx.exec("UPDATE sprint_dialogue_events SET acknowledgement = ? WHERE id = ? AND acknowledgement IS NULL", {value, id});
	});
}

} // namespace concordia::sprints
