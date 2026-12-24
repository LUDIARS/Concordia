// Domain: org-dictionary
// @spec Cc の組織の辞書を Nexus が受け取る約束 (v1)
// 組織の辞書のうち、各自の Nexus へ配る分 (計画の決定 69・71、spec/feature/nexus-cc-dictionary.md)。
// 種類 (kind) と名前ごとに版を積む表 org_dictionary_versions を 1 つ持つ (C++ 版だけの表)。行は足すだけで、消すのも「消した」という版になる。
//   辞書が持つ物   hook・skill・tool・setting と、一覧に無い inject。/v1/dictionary から書く
//   写しを配る物   inject (差し込みの文)・rule (共通ルールと運用ルール)・template (委託テンプレート)。書く口はそれぞれの辞書にあり、
//                  sync が今の中身と最新の版を比べて、違えば版を足す (TS 版や別の口からの編集もここで版になる)
// Cc は一覧と中身を答えるだけで、各 PC へ送り込まない。入れるかは本人が決め、その返事を org_dictionary_installs に残す。
// Thread-safety: org::Store が守る
#pragma once
#include "org/store.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::dictionary {

using lapilli::json::Json;

void ensure_sharing_schema(lapilli::sqlite::Database& db);
//差し込み・ユースケース・配布の表で数として読む列
std::vector<std::string> sharing_integer_columns();

//hook・inject・rule・setting・skill・template・tool
const std::vector<std::string>& share_kinds();
bool is_share_kind(std::string_view kind);
//本人の PC で動く物 (hook・tool・setting)。本人が中身を見てから入れる
bool is_executable(std::string_view kind);
//中身が JSON の種類か (skill と inject は文)
bool is_json_kind(std::string_view kind);
//辞書の口では書けない物なら、書く口の道
std::optional<std::string> edit_place(std::string_view kind, const std::string& name);

struct Change {
	std::int64_t now_ms = 0;
	std::string actor;
	std::string note;
};
//配らずに止めた物 (鍵の形が入っていた)
struct Withheld {
	std::string kind;
	std::string name;
	std::string reason;
};
//写しを配る物の今の中身を版にする。止めた物を返す
std::vector<Withheld> sync_shared(org::Store& store, const Change& change);

//行: seq, kind, name, version, title, summary, meta, content, sha256, size_bytes, executable, removed, managed_by, origin, actor, note, created_at
struct ListQuery {
	std::optional<std::string> kind;
	bool include_removed = false;
	bool with_content = false;
};
std::vector<Json> list_shared(org::Store& store, const ListQuery& query);	//種類と名前の順に最新の版
std::optional<Json> find_shared(org::Store& store, const std::string& kind, const std::string& name);
std::optional<Json> find_shared_version(org::Store& store, const std::string& kind, const std::string& name, std::int64_t version);
std::vector<Json> shared_versions(org::Store& store, const std::string& kind, const std::string& name);	//新しい順 (content は無し)

struct Draft {
	std::string kind;
	std::string name;
	std::string title;
	std::string summary;
	std::string content;	//JSON の種類は JSON の文
};
//断る理由: version_conflict (row に今の行)・not_found・version_not_found・edit_elsewhere・already_removed
struct ShareResult {
	Json row;
	std::string error;
	[[nodiscard]] bool ok() const { return error.empty(); }
};
//expected は今の版 (無い物は 0)。中身が同じなら版を増やさない
ShareResult publish_shared(org::Store& store, const Draft& draft, std::int64_t expected, const Change& change);
ShareResult remove_shared(org::Store& store, const std::string& kind, const std::string& name, std::int64_t expected, const Change& change);
//version の中身を新しい版として積む
ShareResult restore_shared(org::Store& store, const std::string& kind, const std::string& name, std::int64_t version, std::int64_t expected, const Change& change);

// ---- Nexus の側 ----

struct Manifest {
	std::string cursor;	//次に渡す印
	bool complete = true;	//全部の一覧か (印が無い・合わないとき)。違えば印の後に変わった物だけ
	std::vector<Json> rows;	//content は無し
};
Manifest manifest(org::Store& store, const std::optional<std::string>& since);

struct InstallReport {
	std::string kind;
	std::string name;
	std::int64_t version = 0;
	std::string sha256;
	std::string decision;	//installed・declined・removed
	std::optional<std::string> reason;
	std::int64_t decided_at = 0;	//epoch ms
};
struct InstallOutcome {
	std::int64_t accepted = 0;
	std::int64_t ignored = 0;	//同じ版の、前に受けた返事より古いか同じ物
	std::vector<std::pair<std::size_t, std::string>> rejected;	//番号と理由 (unknown_version・hash_mismatch)
};
InstallOutcome apply_installs(org::Store& store, const std::string& site_id, const std::vector<InstallReport>& reports, std::int64_t now_ms);

//拠点と物の組ごとの今の様子。{site_id, kind, name, latest_version, state, installed_version, installed_at, declined_version, declined_reason, declined_at}
//state: current (最新)・outdated (古い版)・orphaned (辞書から消えた物が残る)・declined (入れずに断った)・removed (外した)
struct InstallQuery {
	std::optional<std::string> site_id;
	std::optional<std::string> kind;
	std::optional<std::string> name;
};
std::vector<Json> install_states(org::Store& store, const InstallQuery& query);

} // namespace concordia::dictionary
