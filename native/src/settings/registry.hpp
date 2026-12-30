// Domain: configuration
// 設定の登録簿 (TS 版 src/config/settings/definitions/index.ts の写し)。項目を集め、矛盾 (キーの重なり・どこからも設定できない項目など) を
// 最初に使ったときに std::logic_error で弾く。壊れた定義を通すと「画面に出ているのに保存できない」が起きるため。
#pragma once
#include "settings/definition.hpp"

namespace concordia::settings {

//検査に通らなければ std::logic_error (項目は変えない)
void validate_definitions(const std::vector<SettingDefinition>& definitions);

//全項目 (定義の順)
const std::vector<SettingDefinition>& setting_definitions();

const SettingDefinition* find_setting(std::string_view key);

} // namespace concordia::settings
