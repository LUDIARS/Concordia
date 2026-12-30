// Domain: line-webhook-relay
// LINE webhook のサービス登録 (TS 版 src/line-webhook/targets.ts の写し。spec/feature/line-webhook-relay.md §サービスの登録)。
// 設定 `services.line_webhook_targets` は 1 行 1 件の JSON オブジェクト
// (`{"name","url","host"?,"enabled","channel"?,"keywords"?}`) の一覧で、schema_meta に JSON 配列の文字列として置かれる。
// ここは解釈と検証だけを持ち、どこから読むか (schema_meta) と HTTP は呼び出し側が持つ。
// `channel` の無い行は自分の name をチャネル名とみなす (共用チャネル導入前の `mf` 行がそのまま読める)。
#pragma once
#include <lapilli/json.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace concordia::line_webhook {

inline constexpr std::string_view kTargetsSettingKey = "services.line_webhook_targets";
inline constexpr std::size_t kMaxKeywords = 20;
inline constexpr std::size_t kMaxKeywordLength = 32;

struct Target {
	//サービス名。中継トークンのキーと postback の包みに使う
	std::string name;
	//転送先 URL (http / https)
	std::string url;
	//指定があれば転送時の Host ヘッダをこれにする
	std::optional<std::string> host;
	bool enabled = false;
	//受け口 /hooks/line/:channel の :channel。設定に無ければ name
	std::string channel;
	//呼びかけの言葉。text の本文がこれで始まると、このサービスだけへ回す
	std::vector<std::string> keywords;

	bool operator==(const Target&) const = default;
};

struct TargetParse {
	std::vector<Target> targets;
	//採用しなかった項目の理由 (何件目か + 何が悪いか)
	std::vector<std::string> errors;
};

//英小文字・数字・ハイフンで 64 文字以内 (サービス名・チャネル名)
bool is_name(std::string_view value);

//Host ヘッダに入れてよい形 (ホスト名 / IPv4 + 任意のポート)。改行やパスを通さない (Discord のチャット中継も同じ形)
bool is_host_value(std::string_view value);

//http / https の URL で、資格情報 (user:pass@) を含まない
bool is_http_url(const std::string& raw);

//設定の 1 行 1 件を解釈する。壊れた行と重複名は登録に入れず、理由を返す (line-wh-C-1)
TargetParse parse_targets(const std::vector<std::string>& entries);

//受け口が叩かれたチャネルに属する、有効なサービス (設定順)。空なら呼び出し側は 404 (line-wh-C-2)
std::vector<Target> channel_services(const std::vector<Target>& targets, std::string_view channel);

//登録済みのチャネル名 (enabled は問わない、初出順)
std::vector<std::string> list_channels(const std::vector<Target>& targets);

//設定の保存で使う検証。1 件でも壊れていれば理由 (" / " でつないだもの)
std::optional<std::string> validate_entries(const std::vector<std::string>& entries);

//schema_meta の生値 (JSON 配列の文字列) からサービスを読む。壊れていればサービスなし
std::vector<Target> read_targets(const std::optional<std::string>& raw);

//呼びかけの言葉の検証。前後の空白を落とした値を返す。壊れていれば理由
std::variant<std::vector<std::string>, std::string> normalize_keywords(const lapilli::Json& value);

//設定の生値のうち、name のサービスの keywords だけを差し替えた 1 行 1 件の一覧を返す
//(他の行・他のキーは書き換えない)。サービスが無い・生値が読めなければ nullopt
std::optional<std::vector<std::string>> replace_target_keywords(const std::optional<std::string>& raw, const std::string& name,
	const std::vector<std::string>& keywords);

} // namespace concordia::line_webhook
