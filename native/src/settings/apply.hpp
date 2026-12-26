// Domain: configuration
// 設定の更新の検査 (TS 版 src/config/settings/apply.ts の写し)。受けられない更新は黙って捨てず、理由付きで断る
// (知らないキー・編集できない・型の違い・範囲の外)。ここは純関数で、書くのは ConfigTables::transaction の中の persist。
#pragma once
#include "settings/config_tables.hpp"

#include <lapilli/json.hpp>

#include <variant>

namespace concordia::settings {

struct PreparedUpdate {
	std::string key;
	SettingStore store = SettingStore::Meta;
	std::string db_key;
	//nullopt は上書きを消す (env / 既定へ戻す)
	std::optional<std::string> stored;
	bool secret = false;
};

//応答に出す理由 (TS 版 SettingUpdateError と同じ形)
struct UpdateRejection {
	std::string code;	//unknown_key / not_editable / invalid_value / backend_unavailable
	std::string key;
	std::optional<std::string> managed_by;
	std::optional<std::string> detail;
	[[nodiscard]] lapilli::Json json() const;
};

std::variant<PreparedUpdate, UpdateRejection> prepare_update(const std::string& key, const lapilli::Json& value);

void persist_update(const PreparedUpdate& update, ConfigOps& ops);

} // namespace concordia::settings
