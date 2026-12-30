// Domain: governance
// 組織の登録簿の読み書き (TS 版 src/db/{departments,teams,requester-profiles,subsidiary}-repo.ts と src/departments の決まりの写し。
// 計画の決定 59)。セッションの起動に使う部分 (既定の解決・起動の範囲・子会社の Bot・所有する委託の編集) は写さない。
// 行は表の列の順の JSON。入力の形の検査は http/org_routes、ここは業務の決まりと保存だけ。
#pragma once
#include "org/store.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace concordia::org {

//断る理由。code は TS 版の error の文字列、more は応答に足す欄
struct Refusal {
	std::string code;
	Json more = Json::object();
};

template <class T>
struct Result {
	std::optional<T> value;
	Refusal refusal;	//value が無いとき
};

// ---- 部署 ----

struct DepartmentQuery {
	bool all_organizations = false;
	std::optional<std::string> subsidiary_id;	//無ければ本社
	bool include_archived = false;
};
std::vector<Json> list_departments(Store& store, const DepartmentQuery& query);
std::optional<Json> find_department(Store& store, const std::string& id);
//input は検査を通った本文 (settings は検査の型が既定を当てた物)。鍵が無い項目は今の値のまま
Result<Json> create_department(Store& store, const Clock& clock, const Json& input);
Result<Json> update_department(Store& store, const Clock& clock, const std::string& id, const Json& input);
Result<Json> set_department_archived(Store& store, const Clock& clock, const std::string& id, bool archived);
//委託のテンプレートが在って有効か (TS 版の表。無ければ false)
bool is_active_template(Store& store, const std::string& call_name);

// ---- チーム ----

std::vector<Json> list_teams(Store& store, const std::optional<std::string>& subsidiary_id);
std::optional<Json> find_team(Store& store, const std::string& id_or_slug, bool allow_slug);
std::vector<std::string> team_repos(Store& store, const std::string& team_id);
//subsidiary_not_found・department_not_found・department_archived・department_not_owned_by_requested_organization・team_slug_taken
Result<Json> create_team(Store& store, const Clock& clock, const Json& input);
Result<Json> update_team(Store& store, const Clock& clock, const std::string& id, const Json& input);
std::optional<Json> set_team_suspended(Store& store, const Clock& clock, const std::string& id_or_slug, bool suspended);

// ---- 依頼者メモ (中身を記録や知らせに出さない) ----

std::vector<Json> list_requester_profiles(Store& store, const std::optional<std::string>& subsidiary_id);
Json put_requester_profile(Store& store, const Clock& clock, const Json& input);
bool delete_requester_profile(Store& store, const std::string& id);

// ---- 子会社 ----

std::vector<Json> list_subsidiaries(Store& store);
std::optional<Json> find_subsidiary(Store& store, const std::string& id);
bool subsidiary_name_taken(Store& store, const std::string& name);
struct SubsidiaryName {
	std::string name;
	bool normalized = false;
	std::string source;	//raw / slug / random
};
bool is_subsidiary_name(std::string_view name);
//正しくない名前は断らずに直す (TS 版の LLM によるローマ字化は写さない)
SubsidiaryName resolve_subsidiary_name(Store& store, const Clock& clock, const std::string& raw, const std::string& display_name);
//input は bot_token_enc・app_token_enc に暗号化済みの値を持つ
Json create_subsidiary(Store& store, const Clock& clock, const SubsidiaryName& name, const Json& input);
std::optional<Json> update_subsidiary(Store& store, const Clock& clock, const std::string& id, const Json& input);
bool delete_subsidiary(Store& store, const std::string& id);
std::vector<std::string> subsidiary_projects(Store& store, const std::string& id);
void set_subsidiary_projects(Store& store, const std::string& id, const std::vector<std::string>& projects);
std::vector<std::string> subsidiary_deploy_projects(Store& store, const std::string& id);
void set_subsidiary_deploy_projects(Store& store, const std::string& id, const std::vector<std::string>& projects);
std::vector<Json> subsidiary_deploy_notify(Store& store, const std::string& id);
void set_subsidiary_deploy_notify(Store& store, const std::string& id, const Json& targets);
//所有する委託の写し (読むだけ。TS 版の表が無ければ空)
std::vector<Json> subsidiary_delegations(Store& store, const std::string& id);
std::vector<Json> subsidiary_locks(Store& store, const std::string& id);
void lock_requester(Store& store, const Clock& clock, const std::string& id, const Json& input);
bool unlock_requester(Store& store, const std::string& id, const std::string& platform, const std::string& user_id);
std::vector<Json> subsidiary_requests(Store& store, const std::string& id, std::int64_t limit);
//decision ごとの数 {allow, deny}
Json subsidiary_requests_since(Store& store, const std::string& id, std::int64_t since_ms);

// ---- project code の登録簿からの割り当て ----

//リポジトリの所属チーム・プロジェクトの関係会社を置き換える (空で無し)
void assign_repo_to_teams(Store& store, const std::string& repo_origin, const std::vector<std::string>& team_ids);
void assign_project_to_subsidiaries(Store& store, const std::string& project, const std::vector<std::string>& subsidiary_ids);
//origin・プロジェクト名を変えたとき、所属を新しい名前へ引き継ぐ
void move_repo_assignment(Store& store, const std::string& from, const std::string& to);
void move_project_assignment(Store& store, const std::string& from, const std::string& to);
std::vector<std::pair<std::string, std::string>> repo_assignments(Store& store);	//(repo_origin, team_id)。team_id の順
std::vector<std::pair<std::string, std::string>> project_assignments(Store& store);	//(project, subsidiary_id)。subsidiary_id の順

//管理の一覧 (projects::admin_json) の entries の teams・subsidiaries と、選択肢の teams・subsidiaries を埋める
void add_assignments(Store& store, Json& listing);

} // namespace concordia::org
