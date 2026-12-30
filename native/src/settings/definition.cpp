// Domain: configuration
#include "settings/definition.hpp"

#include "chat_relay/targets.hpp"
#include "line_webhook/targets.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::settings {

namespace {

bool ascii_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool ascii_digit(char c) { return c >= '0' && c <= '9'; }
bool hex_digit(char c) { return ascii_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

//Unicode の一般カテゴリ Cc と Cf (Unicode 16)
bool is_control_or_format(char32_t c) {
	struct Range { char32_t from, to; };
	static constexpr Range kRanges[] = {
		{0x0000, 0x001F}, {0x007F, 0x009F}, {0x00AD, 0x00AD}, {0x0600, 0x0605}, {0x061C, 0x061C}, {0x06DD, 0x06DD}, {0x070F, 0x070F},
		{0x0890, 0x0891}, {0x08E2, 0x08E2}, {0x180E, 0x180E}, {0x200B, 0x200F}, {0x202A, 0x202E}, {0x2060, 0x2064}, {0x2066, 0x206F},
		{0xFEFF, 0xFEFF}, {0xFFF9, 0xFFFB}, {0x110BD, 0x110BD}, {0x110CD, 0x110CD}, {0x13430, 0x1343F}, {0x1BCA0, 0x1BCA3},
		{0x1D173, 0x1D17A}, {0xE0001, 0xE0001}, {0xE0020, 0xE007F},
	};
	return std::any_of(std::begin(kRanges), std::end(kRanges), [c](const Range& r) { return c >= r.from && c <= r.to; });
}

//UTF-16 をコードポイントの並びにする (正規表現の u フラグと同じ数え方)
std::vector<char32_t> code_points(std::string_view value) {
	const auto units = lapilli::text::to_utf16(value);
	std::vector<char32_t> out;
	out.reserve(units.size());
	for (std::size_t i = 0; i < units.size(); ++i) {
		const char32_t unit = units[i];
		if (unit >= 0xD800 && unit <= 0xDBFF && i + 1 < units.size() && units[i + 1] >= 0xDC00 && units[i + 1] <= 0xDFFF) {
			out.push_back(0x10000 + ((unit - 0xD800) << 10) + (units[++i] - 0xDC00));
		} else {
			out.push_back(unit);
		}
	}
	return out;
}

//JS の \s (js_trim が落とす文字と同じ集まり)
bool is_js_space(char32_t c) {
	return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 ||
		c == 0x202F || c == 0x205F || c == 0x3000 || c == 0xFEFF;
}

//8-4-4-4-12 の 16 進 (間のハイフンは任意) がどこかにあるか (TS 版 normalizeNotionId)
bool contains_notion_id(std::string_view text) {
	static constexpr int kGroups[] = {8, 4, 4, 4, 12};
	for (std::size_t start = 0; start < text.size(); ++start) {
		std::size_t at = start;
		bool ok = true;
		for (std::size_t group = 0; group < std::size(kGroups) && ok; ++group) {
			if (group > 0 && at < text.size() && text[at] == '-') ++at;
			for (int i = 0; i < kGroups[group]; ++i, ++at) {
				if (at >= text.size() || !hex_digit(text[at])) {
					ok = false;
					break;
				}
			}
		}
		if (ok) return true;
	}
	return false;
}

//String#split(/\s+/)[0]
std::string first_word(const std::string& item) {
	const auto trimmed = lapilli::text::js_trim(item);
	const auto units = lapilli::text::to_utf16(trimmed);
	std::size_t end = 0;
	while (end < units.size() && !is_js_space(units[end])) ++end;
	return lapilli::text::to_utf8(std::u16string_view(units).substr(0, end));
}

std::optional<std::string> joined(const std::vector<std::string>& errors) {
	if (errors.empty()) return std::nullopt;
	std::string out;
	for (const auto& error : errors) {
		if (!out.empty()) out += " / ";
		out += error;
	}
	return out;
}

} // namespace

const std::vector<SectionInfo>& setting_sections() {
	static const std::vector<SectionInfo> kSections = {
		{SettingSection::Core, "core", "コア", "本体の bind 先・DB・秘密鍵。 変更には再起動が要る。"},
		{SettingSection::Workspace, "workspace", "ワークスペース", "ローカルクローンの走査ルートと GitHub Organization。"},
		{SettingSection::Llm, "llm", "LLM", "report / rule proposer が使う Claude CLI の制御。"},
		{SettingSection::Discord, "discord", "Discord", "Discord bot の接続と挙動。"},
		{SettingSection::Slack, "slack", "Slack", "Slack bot の接続と挙動。"},
		{SettingSection::Session, "session", "セッション管制", "spawn・lost 判定・回収・停止 nudge。"},
		{SettingSection::Compaction, "compaction", "コンパクション", "コンテキスト圧縮の自動発火条件。"},
		{SettingSection::Delegation, "delegation", "委託 (delegation)", "AI 間タスク委託と goal-and-go。"},
		{SettingSection::Harness, "harness", "ハーネス", "prompt 解析・事前調査・実装ゲート。"},
		{SettingSection::Workflow, "workflow", "ワークフロー", "リアクションワークフローと自動提出。"},
		{SettingSection::Services, "services", "兄弟サービス", "Excubitor / Memoria / Anatomia / Thaleia / Villa の接続先。"},
		{SettingSection::Observability, "observability", "observability", "サービス監視・error 自動対応。"},
		{SettingSection::Logging, "logging", "ログ", "ログレベルと出力先。"},
		{SettingSection::Cache, "cache", "キャッシュ", "HTTP キャッシュと Redis。"},
		{SettingSection::PrQueue, "pr-queue", "PR キュー", "GitHub PR 同期と Revisor 連携。"},
		{SettingSection::DeployNotify, "deploy-notify", "デプロイ通知", "service.deployed (Excubitor 反映検知) の webhook 配送先。"},
		{SettingSection::PlaytestNotify, "playtest-notify", "AI プレイテスト通知", "Ingenium の AI プレイテスト感想の Slack 配送先と Tabula への投稿 (Discord は Discord 設定のチャンネル)。"},
		{SettingSection::Github, "github", "GitHub Issue ワークフロー", "Cc ラベルの付いた Issue を修正 → 審査 → GitHub PR まで回す設定。"},
		{SettingSection::Federation, "federation", "マルチ拠点連合", "本社 / 拠点ロールの連合リンク。"},
		{SettingSection::Management, "management", "CDGD マネジメント", "dots 専用の入口 (リモート PC からの 6 操作だけを通す listener)。"},
		{SettingSection::Runtime, "runtime", "runtime 制御", "チャットミュート・予算・上長メンション等の運転スイッチ。"},
	};
	return kSections;
}

std::string_view section_id(SettingSection section) {
	for (const auto& info : setting_sections()) {
		if (info.section == section) return info.id;
	}
	return "";
}

std::string_view kind_name(SettingKind kind) {
	switch (kind) {
		case SettingKind::Boolean: return "boolean";
		case SettingKind::Integer: return "integer";
		case SettingKind::String: return "string";
		case SettingKind::StringList: return "string-list";
		case SettingKind::Enum: return "enum";
		case SettingKind::Secret: return "secret";
		case SettingKind::Json: return "json";
	}
	return "";
}

std::string_view store_name(SettingStore store) {
	switch (store) {
		case SettingStore::Meta: return "meta";
		case SettingStore::Discord: return "discord";
		case SettingStore::Slack: return "slack";
		case SettingStore::Revisor: return "revisor";
		case SettingStore::Github: return "github";
	}
	return "";
}

SettingStore store_of(const SettingDefinition& definition) {
	if (definition.db_store) return *definition.db_store;
	if (definition.section == SettingSection::Discord) return SettingStore::Discord;
	if (definition.section == SettingSection::Slack) return SettingStore::Slack;
	return SettingStore::Meta;
}

bool is_command_name(std::string_view value) {
	if (value.empty() || value.size() > 64 || !ascii_alpha(value.front())) return false;
	return std::all_of(value.begin(), value.end(), [](char c) { return ascii_alpha(c) || ascii_digit(c) || c == '_' || c == '-'; });
}

bool is_display_name(std::string_view value) {
	const auto points = code_points(value);
	if (points.empty() || points.size() > 100) return false;
	return std::none_of(points.begin(), points.end(), is_control_or_format);
}

bool is_clock_time(std::string_view value) {
	const auto colon = value.find(':');
	if (colon == std::string_view::npos || colon == 0 || colon > 2 || value.size() != colon + 3) return false;
	for (std::size_t i = 0; i < value.size(); ++i) {
		if (i != colon && !ascii_digit(value[i])) return false;
	}
	if (colon == 2 && (value[0] > '2' || (value[0] == '2' && value[1] > '3'))) return false;
	return value[colon + 1] <= '5';
}

bool is_http_url_prefix(std::string_view value) {
	return value.starts_with("http://") || value.starts_with("https://");
}

bool is_long_token(std::string_view value) {
	const auto points = code_points(value);
	return points.size() >= 32 && std::none_of(points.begin(), points.end(), is_js_space);
}

std::optional<std::string> validate_notion_roots(const std::vector<std::string>& items) {
	const bool ok = std::all_of(items.begin(), items.end(), [](const std::string& item) { return contains_notion_id(first_word(item)); });
	if (ok) return std::nullopt;
	return "each line must start with a 32-digit Notion page id";
}

std::optional<std::string> validate_line_webhook_targets(const std::vector<std::string>& items) {
	return joined(line_webhook::parse_targets(items).errors);
}

std::optional<std::string> validate_chat_relay_targets(const std::vector<std::string>& items) {
	return joined(chat_relay::parse_targets(items).errors);
}

} // namespace concordia::settings
