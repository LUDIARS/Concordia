// Domain: persistence
// 表示の直前に資格情報らしき文字列を伏せる (TS 版 src/shared/redact-secrets.ts の redactSecrets の写し、P7i)。
// TS 版の正規表現 5 つを同じ順で、同じ当たり方になるように手で書いたもの (std::regex は長い入力で
// 再帰が深くなり落ちうるので使わない)。JS の \s は Unicode の空白も含む (desk::is_js_space)。\b の語の文字は ASCII の [A-Za-z0-9_]。
// これは保険であって認可ではない (秘密を載せない経路の側が一次の担保)。
#pragma once
#include <string>
#include <string_view>

namespace concordia::shared {

//TS 版 redactJsonSecretValues ("api_key": "..." の値を "[REDACTED]" に)
std::string redact_json_secret_values(std::string_view text);
//TS 版 redactSecrets (JSON の値 → Bearer → sk-/ghp_ 形のキー → name=value → --name value の順)
std::string redact_secrets(std::string_view text);

} // namespace concordia::shared
