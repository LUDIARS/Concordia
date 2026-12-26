// Domain: org-dictionary
// 写しを配る物 (差し込みの文・ルール・委託テンプレート) の今の中身を、表から配る形に直す (sharing の内側)。
// 配らない物: 止めたルール、部署・チーム・子会社だけのルール (どの拠点の人がその部署かを Cc が知らない)、巡回のルール (Cc が動かす物)、使わないテンプレート。
// テンプレートは固定のモデルの名前・作業フォルダ・上長の ID を出さず、モデルは役割 (opus・sonnet・haiku・fable) で書く。
// Thread-safety: 渡された Tx だけを使う
#pragma once
#include "org/store.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::dictionary {

using lapilli::json::Json;

struct SharedEntry {
	std::string kind;
	std::string name;
	std::string title;
	std::string summary;
	Json meta = Json::object();
	std::string content;
	std::string managed_by = "dictionary";	//dictionary・inject-sources・harness-rules・rules・delegation-templates
	std::string origin = "organization";	//builtin は既定のまま
};
std::vector<SharedEntry> mirrored_entries(org::Tx& tx);

//モデルの名前か呼び名から役割を読む。読めなければ nullopt
std::optional<std::string> model_role(std::string_view text);
//配る形の JSON (辞書の口の本文と同じ形) を表に書く。title・summary は題と説明
void write_template(org::Tx& tx, const std::string& call_name, const std::string& title, const std::string& summary, const Json& content, std::int64_t now_ms,
	const std::string& new_id);
//使わない印を付ける。無ければ false
bool retire_template(org::Tx& tx, const std::string& call_name, std::int64_t now_ms);

} // namespace concordia::dictionary
