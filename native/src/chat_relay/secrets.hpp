// Domain: discord-chat-relay
// target ごとの中継トークン (TS 版 src/discord-chat-relay/secrets.ts の写し。
// spec/feature/discord-chat-relay.md §中継トークン、DCR-INV-10)。
// 置き場所は TS 版と同じ schema_meta のキー `discord_chat_relay.<target>.relay_token`。渡される store は
// line_webhook::SchemaMetaSettings (TS 版 AdminState.store と同じ secret-box で暗号化・復号する) なので、ここでは二重に暗号化しない。
// 復号できない値 (鍵の入れ替え等)・空の値は未設定と同じに扱う (転送しない)。env からは読まない。
#pragma once
#include "line_webhook/secrets.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace concordia::chat_relay {

//"relay_token" だけ
bool is_secret_field(std::string_view field);

//名前が英小文字・数字・ハイフンでなければ std::invalid_argument (呼び出し側は登録済みの名前だけを渡す)
std::string secret_key(std::string_view target, std::string_view field);

std::optional<std::string> read_relay_token(line_webhook::SettingsStore& store, std::string_view target);

//設定済みかどうかだけ (dcr-C-5)
bool relay_token_set(line_webhook::SettingsStore& store, std::string_view target);

} // namespace concordia::chat_relay
