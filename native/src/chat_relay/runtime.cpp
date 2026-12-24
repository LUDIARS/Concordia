// Domain: discord-chat-relay
#include "chat_relay/runtime.hpp"

#include "chat_relay/secrets.hpp"
#include "line_webhook/line_api.hpp"
#include "line_webhook/notice_push.hpp"
#include "line_webhook/runtime.hpp"
#include "line_webhook/targets.hpp"
#include "shared/secret_box.hpp"

#include <lapilli/text.hpp>

namespace concordia::chat_relay {

namespace {

//作業の列 (転送で最大 5 秒、返事の投稿で REST を待つので Gateway の糸では処理しない)
constexpr unsigned kLaneThreads = 2;
constexpr std::size_t kLaneQueue = 64;

std::optional<std::string> string_at(const lapilli::Json& object, const char* key) {
	if (!object.is_object()) return std::nullopt;
	const auto it = object.find(key);
	if (it == object.end() || !it->is_string()) return std::nullopt;
	return it->get<std::string>();
}

std::optional<std::string> read_raw(line_webhook::SettingsStore& store, std::string_view key) {
	try {
		return store.get(std::string(key));
	} catch (...) {
		return std::nullopt;
	}
}

} // namespace

bool chat_relay_requested(const EnvLookup& env) {
	const auto value = env(kEnableEnv);
	return value && lapilli::text::js_trim(*value) == "1";
}

bool SqliteSessionChannels::contains(const std::string& channel_id) {
	std::lock_guard lock(mutex_);
	//TS 版が作る表。無ければ (TS 版を動かしていない DB) 割り当ては無い
	if (db_.table_columns("discord_session_channels").empty()) return false;
	auto stmt = db_.prepare("SELECT 1 FROM discord_session_channels WHERE channel_id = ? LIMIT 1");
	stmt.bind_all(channel_id);
	return stmt.step();
}

Runtime::Runtime(RuntimeParts parts, const notify::DiscordRest& rest, Log log)
	: settings_(std::move(parts.settings)), talk_links_(std::move(parts.talk_links)), session_channels_(std::move(parts.session_channels)),
	  guild_id_(std::move(parts.guild_id)), rest_(rest), log_(std::move(log)), places_(guild_id_), lane_(kLaneThreads, kLaneQueue) {
	auto* settings = settings_.get();
	auto* links = talk_links_.get();
	line_webhook::NoticePushDeps push;
	push.targets = [settings] {
		std::vector<line_webhook::NoticePushTarget> out;
		for (auto& target : line_webhook::read_targets(read_raw(*settings, line_webhook::kTargetsSettingKey))) {
			const bool enabled = line_webhook::read_push_enabled(*settings, target.name);
			out.push_back(line_webhook::NoticePushTarget{std::move(target), enabled});
		}
		return out;
	};
	push.talk_links = [links] {
		std::vector<line_webhook::PushTalkRow> out;
		for (const auto& row : links->list()) out.push_back(line_webhook::PushTalkRow{row.channel, row.talk_id, row.service, row.is_default});
		return out;
	};
	push.access_token = [settings](const std::string& channel) { return line_webhook::read_channel_secrets(*settings, channel).channel_access_token; };
	push.send = parts.send_push ? std::move(parts.send_push) : line_webhook::make_push_sender(parts.line_api_base);

	ServiceDeps deps;
	deps.targets = [this] { return targets(); };
	deps.relay_token = [settings](const std::string& target) { return chat_relay::read_relay_token(*settings, target); };
	deps.send = std::move(parts.send);
	deps.line_push = line_webhook::make_notice_pusher(std::move(push));
	service_ = std::make_unique<RelayService>(std::move(deps));

	SurfaceDeps surface;
	surface.service = service_.get();
	auto* sessions = session_channels_.get();
	surface.is_session_channel = [sessions](const std::string& channel_id) { return sessions && sessions->contains(channel_id); };
	surface.bot_user_id = [this] {
		std::lock_guard lock(bot_mutex_);
		return bot_user_id_ ? bot_user_id_() : std::optional<std::string>();
	};
	surface.parent_of = [this](const std::string& channel_id) { return parent_of(channel_id); };
	surface.post_reply = [this](const std::string& channel_id, const std::string& message_id, const std::string& content) {
		return rest_.call("POST", "/channels/" + channel_id + "/messages", reply_body(message_id, content)).ok;
	};
	surface.info = log_;
	surface.warn = log_;
	surface_ = std::make_unique<Surface>(std::move(surface));
}

Runtime::~Runtime() {
	stop();
}

std::vector<Target> Runtime::targets() {
	return read_targets(read_raw(*settings_, kTargetsSettingKey));
}

void Runtime::set_bot_user_id(std::function<std::optional<std::string>()> bot_user_id) {
	std::lock_guard lock(bot_mutex_);
	bot_user_id_ = std::move(bot_user_id);
}

std::optional<std::string> Runtime::parent_of(const std::string& channel_id) {
	if (const auto known = places_.find(channel_id)) return *known;
	//Gateway の知らせで見ていないチャンネル: REST で種類と親を読んで覚える (読めなければスレッドでない扱い、覚えない)
	if (!notify::is_snowflake(channel_id)) return std::nullopt;
	const auto result = rest_.call("GET", "/channels/" + channel_id, std::nullopt);
	if (!result.ok || !result.body || !result.body->is_object()) return std::nullopt;
	places_.remember(*result.body);
	return places_.find(channel_id).value_or(std::nullopt);
}

void Runtime::on_dispatch(const notify::GatewayDispatch& dispatch) {
	places_.observe(dispatch.type, dispatch.data);
	if (dispatch.type != "MESSAGE_CREATE") return;
	//自 guild 以外 (DM・他のギルド) は先に落とす
	if (string_at(dispatch.data, "guild_id") != guild_id_) return;
	auto message = parse_message_create(dispatch.data);
	if (!message) return;
	auto* surface = surface_.get();
	const auto log = log_;
	const bool queued = lane_.post([surface, log, message = std::move(*message)] {
		try {
			surface->handle(message);
		} catch (const std::exception&) {
			//中身 (DB の文言など) はログに出さない
			log("discord chat relay failed: internal_error");
		}
	});
	if (!queued) log_("discord chat relay dropped (busy)");
}

void Runtime::stop() {
	lane_.stop();
}

std::unique_ptr<Runtime> create_runtime(const EnvLookup& env, Log log, const std::string& key_file, bool gateway_on,
	const std::optional<std::string>& guild_id, const notify::DiscordRest* rest) {
	if (!chat_relay_requested(env)) return nullptr;
	if (!gateway_on || !guild_id || !rest) {
		throw ChatRelayConfigError(std::string(kEnableEnv) +
			"=1 requires CONCORDIA_DISCORD_ENABLED=1 and CONCORDIA_DISCORD_GATEWAY=1 (with CONCORDIA_DISCORD_GUILD_ID)");
	}
	const auto db_path = env("CONCORDIA_DB_PATH");
	if (!db_path) {
		throw ChatRelayConfigError(std::string(kEnableEnv) + "=1 requires CONCORDIA_DB_PATH (schema_meta / line_talk_links)");
	}
	std::optional<std::string> key;
	try {
		const auto env_key = env("CONCORDIA_SECRET_KEY");
		key = shared::resolve_secret_key(env_key ? std::optional<std::string_view>(*env_key) : std::nullopt, key_file);
	} catch (const shared::SecretBoxError& error) {
		throw ChatRelayConfigError(error.what());
	}
	if (!key) {
		throw ChatRelayConfigError(std::string(kEnableEnv) + "=1 requires CONCORDIA_SECRET_KEY or " + key_file +
			" (the C++ version does not create a key)");
	}
	RuntimeParts parts;
	parts.guild_id = *guild_id;
	try {
		parts.line_api_base = line_webhook::read_line_api_base(env);
	} catch (const line_webhook::LineConfigError& error) {
		throw ChatRelayConfigError(error.what());
	}
	lapilli::sqlite::OpenOptions options;
	options.wal = true;
	options.busy_timeout_ms = 5000;
	try {
		parts.settings = std::make_unique<line_webhook::SchemaMetaSettings>(lapilli::sqlite::Database::open(*db_path, options),
			shared::SecretBox(std::move(*key)));
		parts.talk_links = std::make_unique<line_webhook::SqliteTalkLinkStore>(lapilli::sqlite::Database::open(*db_path, options));
		parts.session_channels = std::make_unique<SqliteSessionChannels>(lapilli::sqlite::Database::open(*db_path, options));
	} catch (const std::exception& error) {
		throw ChatRelayConfigError(std::string("discord chat relay database: ") + error.what());
	}
	return std::make_unique<Runtime>(std::move(parts), *rest, std::move(log));
}

} // namespace concordia::chat_relay
