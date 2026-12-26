// Domain: discord-chat-relay
// Discord チャット中継の転送先登録 (TS 版 src/discord-chat-relay/targets.ts の写し。
// spec/feature/discord-chat-relay.md §転送先の登録、DCR-INV-01・12・13)。
// 設定 `services.discord_chat_relay_targets` は 1 行 1 件の JSON オブジェクト
// (`{"name","url","host"?,"channelIds","noticeChannelIds"?,"enabled"}`) の一覧で、schema_meta に JSON 配列の文字列として置かれる。
// ここは解釈と検証だけを持ち、どこから読むか (schema_meta) と Discord・HTTP は呼び出し側が持つ。
// name / url / host / enabled の形は LINE の転送先 (line_webhook/targets) と同じ。
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::chat_relay {

inline constexpr std::string_view kTargetsSettingKey = "services.discord_chat_relay_targets";

struct Target {
	//ヘッダ X-Concordia-Discord-Target に載る識別子
	std::string name;
	//転送先 URL (http / https)
	std::string url;
	//指定があれば転送時の Host ヘッダをこれにする
	std::optional<std::string> host;
	//中継するチャンネル (この中のスレッドも含む)。1 件以上
	std::vector<std::string> channel_ids;
	//bot / webhook のお知らせだけを中継するチャンネル (この中のスレッドも含む)。省略は空
	std::vector<std::string> notice_channel_ids;
	bool enabled = false;

	bool operator==(const Target&) const = default;
};

struct TargetParse {
	std::vector<Target> targets;
	//採用しなかった項目の理由 (何件目か + 何が悪いか)
	std::vector<std::string> errors;
};

//Discord のチャンネル ID (数字 17〜20 桁)
bool is_channel_id(std::string_view value);

//設定の 1 行 1 件を解釈する。壊れた行・重複名・既に他の target に割り当てたチャンネル (お知らせのチャンネルも含む) を
//含む行は転送先に入れず、理由を返す (dcr-C-1)
TargetParse parse_targets(const std::vector<std::string>& entries);

//設定の保存で使う検証。1 件でも壊れていれば理由 (" / " でつないだもの)
std::optional<std::string> validate_entries(const std::vector<std::string>& entries);

//schema_meta の生値 (JSON 配列の文字列) から転送先を読む。壊れていれば転送先なし
std::vector<Target> read_targets(const std::optional<std::string>& raw);

} // namespace concordia::chat_relay
