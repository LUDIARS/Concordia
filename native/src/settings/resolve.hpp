// Domain: configuration
// 設定の今の値と出所の解決 (TS 版 src/config/settings/resolve.ts・registry.ts の写し)。優先は DB → env → 既定。
// 秘密の値はここで落とし、「設定済みか」だけを返す (口の層で値を返す余地を残さない)。
#pragma once
#include "config/env.hpp"
#include "settings/config_tables.hpp"
#include "settings/definition.hpp"

#include <lapilli/json.hpp>

namespace concordia::settings {

//1 項目の表示 (TS 版 ResolvedSetting と同じ形)。保存した値を復号できなければ ConfigTableError
lapilli::Json resolve_setting(const SettingDefinition& definition, const ConfigReader& db, const config::Env& env);

//セクションの順にまとめた全項目 (空のセクションは落とす)
lapilli::Json settings_by_section(const ConfigReader& db, const config::Env& env);

//カンマ・改行か ; で分けた一覧。前後の空白を落とし、空の要素を捨てる
std::vector<std::string> split_list(std::string_view raw, ListEnvFormat format);

} // namespace concordia::settings
