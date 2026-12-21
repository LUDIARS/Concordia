// 人ごとの個人データの書き出しと削除 (計画の決定 47、P7k)。TS 版 src/db/personal-data-repo.ts・personal-data-sql.ts のうち、
// C++ 版が書く表の分: 社員名簿 (staff_members。platform と platform_user_id で引く) と消去の実行記録 (privacy_erasure_log)。
// 削除は 1 トランザクションで名簿の行を消し、実行記録 (種別・platform・件数だけ。ID と本文は持たない) を 1 行足す
// (消した行が 0 件でも足す。TS 版と同じ)。何度呼んでも同じ結果になる (2 回目は 0 件)。
// TS 版が書いてほかの表 (発言・相談・子会社・組織の予算など) は C++ 版が書かないので触らず、応答の incomplete に挙げる。
// Thread-safety: thread-compatible (呼ぶ側が接続を 1 本ずつ渡す)
#pragma once
#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::retention {

//platform ごとの ID の形 (discord・slack は英数字 1〜64、github は英数字とハイフン 1〜39、cernere は英数字と ._:- 1〜128)
bool is_person_id(std::string_view platform, std::string_view user_id);

//C++ 版が書き出し・削除する保管庫
inline constexpr const char* kPersonStoreStaffMembers = "staff_members";
//TS 版が書き出し・削除して C++ 版が触らない保管庫 (TS 版 PERSON_STORES の並び。応答の incomplete に挙げる)
const std::vector<std::string>& ts_only_person_stores();

struct PersonExport {
	std::string platform;
	std::string platform_user_id;
	std::string exported_at;	//ISO
	lapilli::Json staff_members = lapilli::Json::array();
};
PersonExport export_person(lapilli::sqlite::Database& db, const std::string& platform, const std::string& user_id, std::int64_t now_ms);

//名簿の行を消した件数 (github・cernere は名簿に無いので 0)
std::int64_t erase_person(lapilli::sqlite::Database& db, const std::string& platform, const std::string& user_id, std::int64_t now_ms);

} // namespace concordia::retention
