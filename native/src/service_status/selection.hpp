// Domain: service-status
// 子会社に見せるサービスの選び (TS 版 src/service-status/settings.ts。計画の決定 60、P9)。
// 置き場は discord_config の sub:<子会社の id>::service_status_selection で、TS 版と同じ JSON。
// 無い・壊れた値は「何も見せない」。
#pragma once
#include "service_status/projection.hpp"
#include "service_status/publisher.hpp"

#include <lapilli/json.hpp>

#include <optional>
#include <string>

namespace concordia::service_status {

//sites は 200 個まで各 1〜120 字、services は 1000 個まで各 1〜1500 字。知らない鍵・形の違いは nullopt (TS 版 SelectionSchema)
std::optional<StatusSelection> parse_selection(const lapilli::Json& value);
//sites だけの検査 (候補の問い合わせ)
bool is_site_list(const std::vector<std::string>& sites);
lapilli::Json selection_json(const StatusSelection& selection);

//本社の discord_config から、その子会社の範囲だけを読み書きする口 (鍵に sub:<id>:: を前置きする)
StatusStore subsidiary_store(StatusStore headquarters, const std::string& subsidiary_id);

StatusSelection read_selection(const StatusStore& subsidiary);
//重なりを落として並べ替えて書く
void write_selection(const StatusStore& subsidiary, const StatusSelection& selection);

} // namespace concordia::service_status
