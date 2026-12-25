// project code の登録簿の読み取り (TS 版 src/db/project-codes-repo.ts の読み取りと src/db/project-code-renames.ts の写し)。
// 表 project_codes と project_code_renames は TS 版と同じ形で、同じ DB のファイルを別の接続で使う。
//   - 表が無ければ TS 版の移行 (71・89・91・97・99・100・103・108・109、改名は 133) の後と同じ形で作る。あれば要る列を確かめる
//     (足りなければ起動しない)。public_issues (移行 135、バグバウンティ) は作らない。バウンティの表と一緒に P9 で決める。
//     列があれば読み、無ければ 0 として扱う (TS 版の `=== 1` と同じ結果)
//   - 書き込み (登録・更新・削除・改名の記録) は写していない (P8)
//   - TS 版は表の写しを持って 15 秒ごとに読み直したが、C++ 版は読むたびに DB を読む (別のプロセスの書き込みもすぐ見える)
// 真偽の列は TS 版の `row.x === 1` と同じく、数の 1 だけを真にする (SQL の typeof で数かどうかも見る)。
// 大小を無視した比べ方は ASCII だけ (計画の決定 14)。接続 1 本を mutex で守る。
#pragma once
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::projects {

class ProjectCodesSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

void ensure_project_codes_schema(lapilli::sqlite::Database& db);

struct ProjectCodeRow {
	std::string code;
	std::string project;
	std::string repo_path;
	std::optional<std::string> repo_origin;
	bool domain_review = false;
	bool ddd_enabled = false;
	bool contract_enabled = false;
	bool tests_required = false;
	bool ontime_tests_required = false;
	bool conflux_flow = false;
	//保存値のまま (JSON の配列のはず。読み方は views の deploy_notify_json)
	std::string deploy_notify = "[]";
	std::optional<std::string> deploy_notification;
	std::optional<std::string> release_notification;
	std::optional<std::string> revisor_workflow;
	bool github_issue_workflow = false;
	bool public_issues = false;
	std::string added_by;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
};

struct ProjectCodeRename {
	std::string from_code;
	std::string to_code;
	std::int64_t renamed_at = 0;
};

//code ごとの旧 code (新しい順)。A→B→C なら C は [B, A]。いま登録されている code は旧 code として返さない
//(同じ code が別のプロジェクトで登録し直されていれば、それを指すタスクは付け替えの対象ではない)。改名の輪は 1 周で止める
std::map<std::string, std::vector<std::string>> renamed_from_by_code(const std::vector<ProjectCodeRename>& renames,
	const std::vector<std::string>& registered);

class ProjectCodesRepository {
public:
	//ensure_project_codes_schema を済ませた接続を渡す
	explicit ProjectCodesRepository(lapilli::sqlite::Database db);

	//code の順 (BINARY)
	std::vector<ProjectCodeRow> list() const;
	std::optional<ProjectCodeRow> find_by_code(const std::string& code) const;
	//repo_origin (owner/repo) で引く。保存値と引数を normalize_repo_origin で揃えてから ASCII の大小を畳んで比べる
	std::optional<ProjectCodeRow> find_by_repo_origin(const std::string& repo_origin) const;
	//作業ディレクトリで引く。完全一致 → 配下 → 「同じ親で basename が <登録の basename>- で始まる」(worktree) の順
	std::optional<ProjectCodeRow> find_by_repo_path(const std::string& repo_path) const;
	//改名の記録 (id の順)
	std::vector<ProjectCodeRename> renames() const;
	//登録中の code ごとの旧 code (改名の無い code は含まない)
	std::map<std::string, std::vector<std::string>> renamed_from() const;

private:
	std::vector<ProjectCodeRow> query_rows(const std::string& where, const std::vector<std::string>& params) const;

	mutable lapilli::sqlite::Database db_;
	mutable std::mutex mutex_;
};

} // namespace concordia::projects
