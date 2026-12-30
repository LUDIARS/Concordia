// Domain: chat-platforms
#include "slack/config.hpp"

#include <algorithm>

namespace concordia::slack {

namespace {

std::string trim(const std::optional<std::string>& value) {
	if (!value) return {};
	const auto first = value->find_first_not_of(" \t\r\n");
	if (first == std::string::npos) return {};
	const auto last = value->find_last_not_of(" \t\r\n");
	return value->substr(first, last - first + 1);
}

//ヘッダーに載せる値なので、見える ASCII だけを受ける (改行や空白で別のヘッダーを作らせない)
bool header_safe(std::string_view token) {
	if (token.empty()) return false;
	return std::all_of(token.begin(), token.end(), [](char c) { return c > 0x20 && c < 0x7f; });
}

} // namespace

std::map<std::string, std::string> read_slack_config_table(lapilli::sqlite::Database& db) {
	std::map<std::string, std::string> out;
	const auto columns = db.table_columns("slack_config");
	if (columns.empty()) return out;
	for (const char* name : {"key", "value"}) {
		if (std::find(columns.begin(), columns.end(), name) == columns.end()) throw SlackConfigError(std::string("slack_config lacks column: ") + name);
	}
	auto stmt = db.prepare("SELECT key, value FROM slack_config");
	stmt.for_each([&out](const lapilli::sqlite::Statement& s) { out[s.column_text(0)] = s.column_text(1); });
	return out;
}

std::optional<std::string> decode_stored(const std::map<std::string, std::string>& stored, const char* key, const shared::SecretBox* box) {
	const auto it = stored.find(key);
	if (it == stored.end()) return std::nullopt;
	if (!shared::is_encrypted(it->second)) return it->second;
	if (!box) throw SlackConfigError(std::string("slack_config.") + key + " is encrypted but no secret key is available (CONCORDIA_SECRET_KEY or concordia.secret.key)");
	auto plain = box->decrypt(it->second);
	//TS 版と同じく、読めない値は黙って env に戻さない
	if (!plain) throw SlackConfigError(std::string("cannot decrypt persisted Slack setting: ") + key);
	return plain;
}

bool is_channel_id(std::string_view text) {
	if (text.size() < 9 || text.size() > 20) return false;
	if (text[0] != 'C' && text[0] != 'G') return false;
	return std::all_of(text.begin(), text.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); });
}

std::optional<SlackConfig> resolve_slack_config(const EnvLookup& env, const std::map<std::string, std::string>& stored, const shared::SecretBox* box) {
	if (trim(env(kEnableEnv)) != "1") return std::nullopt;
	//TS 版と同じく、DB にあれば DB、無ければ env (キーごと)
	if (const auto enabled = decode_stored(stored, kKeyEnabled, box); enabled && *enabled != "1") return std::nullopt;
	const auto pick = [&](const char* key, const char* env_name) {
		const auto from_db = decode_stored(stored, key, box);
		return from_db ? trim(from_db) : trim(env(env_name));
	};
	SlackConfig config;
	config.bot_token = pick(kKeyBotToken, "CONCORDIA_SLACK_BOT_TOKEN");
	config.app_token = pick(kKeyAppToken, "CONCORDIA_SLACK_APP_TOKEN");
	config.channel_id = pick(kKeyChannel, "CONCORDIA_SLACK_CHANNEL_ID");
	if (config.bot_token.empty()) throw SlackConfigError(std::string(kEnableEnv) + "=1 requires a bot token (slack_config.bot_token_enc or CONCORDIA_SLACK_BOT_TOKEN)");
	if (!header_safe(config.bot_token)) throw SlackConfigError("the Slack bot token has characters that cannot be sent");
	if (!is_channel_id(config.channel_id)) {
		throw SlackConfigError(std::string(kEnableEnv) + "=1 requires the hub channel (slack_config.channel_id or CONCORDIA_SLACK_CHANNEL_ID, a Slack channel id)");
	}
	if (trim(env(kSocketModeEnv)) == "1") {
		config.socket_mode = true;
		if (config.app_token.rfind("xapp-", 0) != 0 || !header_safe(config.app_token)) {
			throw SlackConfigError(std::string(kSocketModeEnv) + "=1 requires an app-level token xapp-... (slack_config.app_token_enc or CONCORDIA_SLACK_APP_TOKEN)");
		}
	}
	const auto base = trim(env(kApiBaseEnv));
	if (!base.empty()) {
		//試験用だけ。本番は https://slack.com/api に決めておく
		if (base.rfind("http://127.0.0.1:", 0) != 0) throw SlackConfigError(std::string(kApiBaseEnv) + " must be http://127.0.0.1:<port> (tests)");
		config.api_base = base;
		while (!config.api_base.empty() && config.api_base.back() == '/') config.api_base.pop_back();
		config.loopback = true;
	}
	return config;
}

std::optional<SlackConfig> load_slack_config(const EnvLookup& env, const std::optional<std::string>& db_path,
	const lapilli::sqlite::OpenOptions& db_options, const std::string& key_file) {
	if (trim(env(kEnableEnv)) != "1") return std::nullopt;
	//催促の写しは管制カードの DB を読むので、Discord と同じく DB を要る
	if (!db_path) throw SlackConfigError(std::string(kEnableEnv) + "=1 requires CONCORDIA_DB_PATH (control card reminders, slack_config)");
	std::map<std::string, std::string> stored;
	try {
		auto db = lapilli::sqlite::Database::open(*db_path, db_options);
		stored = read_slack_config_table(db);
	} catch (const SlackConfigError&) {
		throw;
	} catch (const std::exception& error) {
		throw SlackConfigError(std::string("slack_config: ") + error.what());
	}
	std::optional<shared::SecretBox> box;
	//鍵は暗号化した値を読むときだけ要る (env だけで使うときは鍵が無くてよい)
	const bool any_encrypted = std::any_of(stored.begin(), stored.end(), [](const auto& row) { return shared::is_encrypted(row.second); });
	if (any_encrypted) {
		try {
			const auto env_key = env("CONCORDIA_SECRET_KEY");
			if (auto key = shared::resolve_secret_key(env_key ? std::optional<std::string_view>(*env_key) : std::nullopt, key_file)) {
				box.emplace(std::move(*key));
			}
		} catch (const shared::SecretBoxError& error) {
			throw SlackConfigError(error.what());
		}
	}
	return resolve_slack_config(env, stored, box ? &*box : nullptr);
}

} // namespace concordia::slack
