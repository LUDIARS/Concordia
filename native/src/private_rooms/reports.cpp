// Domain: consultation
#include "private_rooms/reports.hpp"

#include "notify/discord_rest.hpp"
#include "shared/unicode.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::private_rooms {

namespace {

constexpr long long kMaxName = 100;
constexpr std::size_t kMaxText = 2000;
constexpr std::size_t kMaxKey = 200;
constexpr long long kMaxError = 300;

constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS private_channels (
  id TEXT PRIMARY KEY, request_key TEXT UNIQUE, name TEXT NOT NULL, viewer_user_ids TEXT NOT NULL, initial_text TEXT, initial_message_id TEXT, guild_id TEXT,
  channel_id TEXT UNIQUE, status TEXT NOT NULL CHECK(status IN ('pending', 'ready', 'failed')), error TEXT, created_by_session_id TEXT,
  created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_private_channels_status ON private_channels(status, created_at);
)SQL";

ReportRequest refused(const char* error) { return {error, Json(nullptr), false}; }

Json view_of(const Json& row) {
	const auto guild = org::text_of(row, "guild_id");
	const auto channel = org::text_of(row, "channel_id");
	const bool ready = row.at("status") == "ready" && guild && channel;
	return Json{{"id", row.at("id")}, {"status", row.at("status")}, {"channel_id", row.at("channel_id")},
		{"url", ready ? Json("https://discord.com/channels/" + *guild + "/" + *channel) : Json(nullptr)}, {"error", row.at("error")}};
}

bool missing(const Json& body, const char* name) { return !body.contains(name) || body.at(name).is_null(); }

//Discord の利用者 ID (17〜20 桁)
bool is_user_id(const Json& value) { return value.is_string() && notify::is_snowflake(value.get_ref<const std::string&>()); }

//断りなら空の配列に error を入れる
std::vector<std::string> viewers_of(const Json& body, const std::optional<std::string>& default_viewer, const char*& error) {
	if (missing(body, "viewer_user_ids")) {
		const auto admin = lapilli::text::js_trim(default_viewer.value_or(""));
		if (is_user_id(Json(admin))) return {admin};
		error = "no_viewers";
		return {};
	}
	const auto& value = body.at("viewer_user_ids");
	if (!value.is_array() || !std::all_of(value.begin(), value.end(), is_user_id)) {
		error = "invalid_viewer_user_ids";
		return {};
	}
	std::vector<std::string> out;
	for (const auto& id : value) {
		if (std::find(out.begin(), out.end(), id.get<std::string>()) == out.end()) out.push_back(id.get<std::string>());
	}
	if (out.empty()) error = "no_viewers";
	return out;
}

} // namespace

void ensure_report_schema(lapilli::sqlite::Database& db) { db.exec(kSchema); }

std::string normalized_channel_name(const std::string& raw) {
	std::string out;
	const auto units = lapilli::text::to_utf16(shared::unicode_lower(raw));
	for (std::size_t i = 0; i < units.size(); ++i) {
		std::u16string_view one(units.data() + i, 1);
		if (units[i] >= 0xD800 && units[i] < 0xDC00 && i + 1 < units.size()) one = std::u16string_view(units.data() + i++, 2);
		auto piece = lapilli::text::to_utf8(one);
		if (lapilli::text::js_trim(piece).empty()) piece = "-";	//空白
		const char c = piece[0];
		const bool ascii = static_cast<unsigned char>(c) < 0x80;
		if (!ascii) out += piece;
		else if (((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || (c == '-' && !out.empty() && out.back() != '-'))) out += c;
	}
	while (!out.empty() && out.back() == '-') out.pop_back();
	return lapilli::text::js_slice(out, 0, kMaxName);
}

ReportRequest ReportRooms::request(const Json& body, const std::optional<std::string>& default_viewer) {
	std::optional<std::string> key;
	if (!missing(body, "key")) {
		if (!body.at("key").is_string()) return refused("invalid_key");
		key = lapilli::text::js_trim(body.at("key").get<std::string>());
		if (key->empty() || lapilli::text::js_length(*key) > kMaxKey) return refused("invalid_key");
		//同じ key は同じ行。中身の検査より先に返し、送り直しで失敗させない
		if (const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM private_channels WHERE request_key = ?", {*key}); })) {
			return {"", view_of(*row), false};
		}
	}
	const auto name = body.contains("name") && body.at("name").is_string() ? normalized_channel_name(body.at("name").get<std::string>()) : std::string();
	if (name.empty()) return refused("invalid_name");
	const char* error = nullptr;
	const auto viewers = viewers_of(body, default_viewer, error);
	if (error) return refused(error);
	std::string text;
	if (!missing(body, "text")) {
		if (!body.at("text").is_string()) return refused("invalid_text");
		text = lapilli::text::js_trim(body.at("text").get<std::string>());
		if (lapilli::text::js_length(text) > kMaxText) return refused("invalid_text");
	}
	const auto session = body.contains("session_id") && body.at("session_id").is_string()
		? lapilli::text::js_slice(lapilli::text::js_trim(body.at("session_id").get<std::string>()), 0, 200) : std::string();
	const auto id = clock_.id("prc_");
	const auto now = clock_.now_ms();
	const auto text_or_null = [](const std::string& value) { return value.empty() ? Json(nullptr) : Json(value); };
	return store_.write([&](org::Tx& tx) -> ReportRequest {
		tx.exec("INSERT INTO private_channels(id, request_key, name, viewer_user_ids, initial_text, status, created_by_session_id, created_at, updated_at) "
			"VALUES (?, ?, ?, ?, ?, 'pending', ?, ?, ?)",
			{id, org::or_null(key), name, lapilli::json::stringify(Json(viewers)), text_or_null(text), text_or_null(session), now, now});
		return {"", view_of(tx.first("SELECT * FROM private_channels WHERE id = ?", {id}).value()), true};
	});
}

std::optional<Json> ReportRooms::view(const std::string& id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM private_channels WHERE id = ?", {id}); });
	return row ? std::optional(view_of(*row)) : std::nullopt;
}

void ReportRooms::settle(const std::string& id, const char* status, const Json& error) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE private_channels SET status = ?, error = ?, updated_at = ? WHERE id = ? AND status = 'pending'", {status, error, clock_.now_ms(), id});
	});
}

void ReportRooms::provision_pending(const teams::Guild& guild, const CategoryMemory& category, const std::function<void(const std::string&)>& log) {
	const auto rows = store_.read([](org::Tx& tx) { return tx.query("SELECT * FROM private_channels WHERE status = 'pending' ORDER BY created_at, id"); });
	for (const auto& row : rows) {
		const auto id = row.at("id").get<std::string>();
		try {
			provision(row, guild, category);
			settle(id, "ready", nullptr);
		} catch (const std::exception& error) {
			const auto reason = lapilli::text::js_slice(error.what(), 0, kMaxError);
			settle(id, "failed", reason);
			if (log) log("private channel failed id=" + id + ": " + reason);
		}
	}
}

void ReportRooms::provision(const Json& row, const teams::Guild& guild, const CategoryMemory& category) {
	const auto id = row.at("id").get<std::string>();
	const auto viewers = lapilli::json::parse(row.at("viewer_user_ids").get<std::string>()).get<std::vector<std::string>>();
	if (viewers.empty()) throw std::runtime_error("no viewers");
	auto channel_id = org::text_of(row, "channel_id");
	if (channel_id) {
		//前回の途中で止まった。作り直さず、閲覧者を置き直して続ける
		auto channel = guild.channel(*channel_id);
		if (!channel || !channel->is(teams::ChannelType::text)) throw std::runtime_error("recorded channel is missing");
		for (const auto& viewer : viewers) grant_viewer(guild, *channel, viewer, "private channel resumed");
	} else {
		const auto bot_id = guild.bot_user_id();
		const auto parent = ensure_category(guild, bot_id, category, kPrivateCategory);
		channel_id = create_closed(guild, bot_id, parent, row.at("name").get<std::string>(), viewers, "private channel").id;
		store_.write([&](org::Tx& tx) {
			return tx.exec("UPDATE private_channels SET guild_id = ?, channel_id = ?, updated_at = ? WHERE id = ?", {guild.id(), *channel_id, clock_.now_ms(), id});
		});
	}
	if (row.at("initial_text").is_null() || !row.at("initial_message_id").is_null()) return;
	const auto sent = guild.send(*channel_id, Json{{"content", row.at("initial_text")}, {"allowed_mentions", Json{{"parse", Json::array()}}}});
	store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE private_channels SET initial_message_id = ?, updated_at = ? WHERE id = ?", {org::or_null(org::text_of(sent, "id")), clock_.now_ms(), id});
	});
}

} // namespace concordia::private_rooms
