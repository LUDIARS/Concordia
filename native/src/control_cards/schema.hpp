// Domain: control-cards
// control_cards の表 (TS 版 migration 156 / 158 / 161 の後の形)。
// C++ 版は TS 版の移行の台帳を回さない。表が無ければ同じ形で作り、あれば要る列を確かめる。
// 持ち主の列 owner_user_id だけは C++ 版で足す (無ければ ALTER TABLE ADD COLUMN。TS 版はこの列を読まない)。
#pragma once
#include <lapilli/sqlite.hpp>

#include <stdexcept>
#include <string>

namespace concordia::control_cards {

class SchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

void ensure_schema(lapilli::sqlite::Database& db);

} // namespace concordia::control_cards
