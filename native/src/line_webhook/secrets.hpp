// Domain: line-webhook-relay
// LINE の秘密値と push の設定の読み書き (TS 版 src/line-webhook/channel-secrets.ts と push-token.ts (保存) の写し。
// spec/feature/line-webhook-relay.md §秘密値)。
// 置き場所は TS 版と同じ schema_meta の同じキー (`line_webhook.channel.<channel>.*`・`line_webhook.service.<service>.*`)。
// TS 版の AdminState.store と同じく secret-box (`enc:v1:...`) で暗号化して書き、読むときに復号する
// (TS 版が書いた値をそのまま読め、C++ 版が書いた値を TS 版が読める)。平文で残っている値は TS 版と同じくそのまま読む
// (TS 版はそのとき暗号化し直すが、C++ 版は読み取りでは書かない)。復号できない値・空の値は未設定と同じに扱う。
// サービスの登録 (`services.line_webhook_targets`) も同じ口で読み書きする (TS 版でも同じ store を通る)。
#pragma once
#include "shared/secret_box.hpp"

#include <lapilli/sqlite.hpp>

#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace concordia::line_webhook {

class SettingsSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//schema_meta の key / value (値は復号したもの)
class SettingsStore {
public:
	virtual ~SettingsStore() = default;
	//無い・復号できないときは nullopt
	virtual std::optional<std::string> get(const std::string& key) = 0;
	virtual void set(const std::string& key, const std::string& value) = 0;
	virtual void remove(const std::string& key) = 0;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class SchemaMetaSettings final : public SettingsStore {
public:
	//schema_meta が無ければ TS 版と同じ形で作り、あれば key / value の列を確かめる
	SchemaMetaSettings(lapilli::sqlite::Database db, shared::SecretBox box);
	std::optional<std::string> get(const std::string& key) override;
	void set(const std::string& key, const std::string& value) override;
	void remove(const std::string& key) override;

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	shared::SecretBox box_;
};

//テスト用 (値はそのまま持つ)。broken にしたキーは「復号できない」として nullopt を返す
//Thread-safety: thread-safe (get・set・remove は mutex_ の中)。例外は rows と broken で、ほかの糸が使う前後にだけ直に触る。再入: 呼び返しは無い
class MemorySettings final : public SettingsStore {
public:
	std::optional<std::string> get(const std::string& key) override;
	void set(const std::string& key, const std::string& value) override;
	void remove(const std::string& key) override;
	std::map<std::string, std::string> rows;
	bool broken = false;

private:
	std::mutex mutex_;
};

struct ChannelSecrets {
	std::optional<std::string> channel_secret;
	std::optional<std::string> channel_access_token;
};

//"channel_secret" / "channel_access_token"
bool is_channel_secret_field(std::string_view field);

//名前は英小文字・数字・ハイフン (違えば std::invalid_argument。呼び出し側は登録済みの名前だけを渡す)
std::string channel_secret_key(std::string_view channel, std::string_view field);
std::string service_key(std::string_view service, std::string_view field);

//空の値も未設定と同じ
std::optional<std::string> read_setting(SettingsStore& store, const std::string& key);

ChannelSecrets read_channel_secrets(SettingsStore& store, std::string_view channel);
std::optional<std::string> read_relay_token(SettingsStore& store, std::string_view service);
std::optional<std::string> read_push_token_hash(SettingsStore& store, std::string_view service);
//"true" のときだけ有効 (既定は無効)
bool read_push_enabled(SettingsStore& store, std::string_view service);
void write_push_enabled(SettingsStore& store, std::string_view service, bool enabled);
//新しいトークンを作ってハッシュだけを保存し、平文を返す (呼び出し側が一度だけ画面に出す)。古いトークンは効かなくなる
std::string issue_push_token(SettingsStore& store, std::string_view service);

} // namespace concordia::line_webhook
