// Domain: configuration
// 設定の登録簿の型 (TS 版 src/config/settings/types.ts・sections.ts・store-of.ts の写し。計画の決定 52)。
// 「この Concordia にどんな設定があり、値がどこ (db / env / default / none) から来たか」を 1 か所で答えるための項目の定義。
// 項目の一覧は definitions/、値の解決は resolve、更新の検査は apply、保存は config_tables。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace concordia::settings {

//Json は「あること」と今の値の表示だけ (編集は専用の画面。managed_by が要る)
enum class SettingKind { Boolean, Integer, String, StringList, Enum, Secret, Json };

enum class SettingSection {
	Core, Workspace, Llm, Discord, Slack, Session, Compaction, Delegation, Harness, Workflow, Services, Observability, Logging, Cache,
	PrQueue, DeployNotify, PlaytestNotify, Github, Federation, Management, Runtime,
};

//値を置く表。Meta は schema_meta、ほかは <名前>_config
enum class SettingStore { Meta, Discord, Slack, Revisor, Github };

struct EmptyMap {
	bool operator==(const EmptyMap&) const = default;
};

//monostate は「既定なし」(未設定なら機能しない)
using SettingDefault = std::variant<std::monostate, bool, std::int64_t, std::string_view, std::vector<std::string_view>, EmptyMap>;

//文字列の形の制約。text は TS 版の正規表現の文字列 (応答に出す)、matches はその判定
struct StringPattern {
	std::string_view text;
	std::string_view description;
	bool (*matches)(std::string_view value) = nullptr;
};

enum class ListEnvFormat { Semicolon, CommaOrNewline };

struct SettingDefinition {
	//登録簿の中で一意な安定したキー
	std::string_view key{};
	SettingSection section{};
	std::string_view label{};
	std::string_view description{};
	SettingKind kind{};
	//env_name と db_key の少なくとも一方は要る
	std::optional<std::string_view> env_name{};
	std::optional<std::string_view> db_key{};
	//省略時はセクションから決まる (store_of)
	std::optional<SettingStore> db_store{};
	SettingDefault default_value{};
	//false なら env か専用の画面でしか変えられない (PUT は 400)
	bool editable = false;
	std::vector<std::string_view> enum_values{};
	std::optional<std::int64_t> min_value{};
	std::optional<std::int64_t> max_value{};
	std::optional<StringPattern> pattern{};
	std::optional<ListEnvFormat> list_env_format{};
	std::optional<std::string_view> managed_by{};
	//StringList の項目ごとの検査。壊れていれば理由
	std::optional<std::string> (*validate_items)(const std::vector<std::string>& items) = nullptr;
	//あれば保存値によらず実効値を false に固定し、この理由を添える (個人契約で止めた機能。TS 版 effectiveOverride)
	std::optional<std::string_view> stopped_note{};
};

struct SectionInfo {
	SettingSection section;
	std::string_view id;
	std::string_view label;
	std::string_view description;
};

//並びがそのまま設定の画面の表示順
const std::vector<SectionInfo>& setting_sections();
std::string_view section_id(SettingSection section);
std::string_view kind_name(SettingKind kind);
std::string_view store_name(SettingStore store);

//読む側と書く側が同じ規則で表を決める (別々に決めると「書いた先と読む先が違う」になる)
SettingStore store_of(const SettingDefinition& definition);

//StringPattern の判定
bool is_command_name(std::string_view value);	//^[A-Za-z][A-Za-z0-9_-]{0,63}$
bool is_display_name(std::string_view value);	//制御文字・書式文字 (Cc・Cf) を含まない 1〜100 文字
bool is_clock_time(std::string_view value);	//H:MM か HH:MM
bool is_http_url_prefix(std::string_view value);	//http:// か https:// で始まる
bool is_long_token(std::string_view value);	//空白を含まない 32 文字以上

//StringList の検査
std::optional<std::string> validate_notion_roots(const std::vector<std::string>& items);
std::optional<std::string> validate_line_webhook_targets(const std::vector<std::string>& items);
std::optional<std::string> validate_chat_relay_targets(const std::vector<std::string>& items);

} // namespace concordia::settings
