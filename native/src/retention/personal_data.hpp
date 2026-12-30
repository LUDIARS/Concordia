// Domain: data-retention
// 人ごとの個人データの書き出しと削除 (計画の決定 47、P7k)。TS 版 src/db/personal-data-repo.ts・personal-data-sql.ts のうち、
// C++ 版が書く表の分: 社員名簿 (staff_members。platform と platform_user_id で引く)・Web Push の購読した人 (cernere の利用者) と
// 消去の実行記録 (privacy_erasure_log)。チームの議論の投稿 (team_discussion_messages) は表があるときの discord だけ、ナレッジ検索の質問は slack だけ。
// 削除は 1 トランザクションで名簿の行を消し、実行記録 (種別・platform・件数だけ。ID と本文は持たない) を 1 行足す
// (消した行が 0 件でも足す。TS 版と同じ)。何度呼んでも同じ結果になる (2 回目は 0 件)。
// TS 版が書いてほかの表 (発言・相談・子会社・組織の予算など) は C++ 版が書かないので触らず、応答の incomplete に挙げる。
// Thread-safety: thread-compatible (呼ぶ側が接続を 1 本ずつ渡す)
#pragma once
#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::retention {

//platform ごとの ID の形 (discord・slack は英数字 1〜64、github は英数字とハイフン 1〜39、cernere は英数字と ._:- 1〜128)
bool is_person_id(std::string_view platform, std::string_view user_id);

//C++ 版が書き出し・削除する保管庫
inline constexpr const char* kPersonStoreStaffMembers = "staff_members";
//Cernere の利用者が購読した Web Push (表があるときだけ。購読値は資格情報なので書き出さない)
inline constexpr const char* kPersonStoreWebPush = "web_push_subscriptions";
//チームの議論の投稿 (discord で表があるときだけ。消すときは本文を空にし、投稿した人を伏せる)
inline constexpr const char* kPersonStoreTeamDiscussion = "team_discussion_messages";
//ナレッジ検索の質問 (slack で表があるときだけ。消すときは質問の文・試すための資料・質問した人を空にする)
inline constexpr const char* kPersonStoreKnowledgeSearch = "knowledge_search_requests";
//TS 版が書き出し・削除して C++ 版が触らない保管庫 (TS 版 PERSON_STORES の並び。応答の incomplete に挙げる)
const std::vector<std::string>& ts_only_person_stores();

struct PersonExport {
	std::string platform;
	std::string platform_user_id;
	std::string exported_at;	//ISO
	lapilli::Json staff_members = lapilli::Json::array();
	std::optional<lapilli::Json> web_push;	//{client_id, bound_at} の並び
	std::optional<lapilli::Json> team_discussion;	//{team_id, channel_id, message_id, content, revision} の並び
	std::optional<lapilli::Json> knowledge_search;	//{id, channel, query, state, received_at} の並び
};
PersonExport export_person(lapilli::sqlite::Database& db, const std::string& platform, const std::string& user_id, std::int64_t now_ms);

struct PersonErased {
	std::int64_t staff_members = 0;	//github・cernere は名簿に無いので 0
	std::optional<std::int64_t> web_push;	//cernere で表があるときだけ
	std::optional<std::int64_t> team_discussion;	//discord で表があるときだけ
	std::optional<std::int64_t> knowledge_search;	//slack で表があるときだけ
};
PersonErased erase_person(lapilli::sqlite::Database& db, const std::string& platform, const std::string& user_id, std::int64_t now_ms);

} // namespace concordia::retention
