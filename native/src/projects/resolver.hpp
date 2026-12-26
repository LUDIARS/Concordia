// Domain: project-code-registry
// 登録簿から作業ディレクトリ・文の中のプロジェクトを引く (TS 版 src/projects/project-resolver.ts と
// src/projects/project-code-case.ts の写し)。
//   - code は大小を区別する。プロジェクト名は大小を無視する (ASCII だけ、計画の決定 14)
//   - workspace root (Castra、code "Ar") は、ほかに 1 つでも code があれば落とす
// 大小だけが違う code の警告は登録の口 (P8) が使う。
#pragma once
#include "projects/registry.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::projects {

struct ProjectTarget {
	std::string code;
	std::string project;
	std::string cwd;
};

class ProjectResolver {
public:
	explicit ProjectResolver(const std::vector<ProjectCodeRow>& rows);

	//登録に当たらなければディレクトリの末尾の名前 (それも無ければ "Session")
	std::string code_for_repo(const std::string& repo_path) const;
	//当たった code を最初に出た順に重ねずに
	std::vector<std::string> codes_for_repos(const std::vector<std::string>& repo_paths) const;
	//[code] → 単独の code (長い順) → プロジェクト名 (長い順、大小を無視) の順に探す
	std::optional<ProjectTarget> target_from_text(const std::string& title, const std::string& body = "") const;

private:
	std::optional<ProjectTarget> target_for_repo(const std::string& repo_path) const;

	std::vector<ProjectCodeRow> rows_;
	std::vector<ProjectTarget> targets_;
};

struct CaseCollisionWarning {
	std::string code;
	std::vector<std::string> conflicts_with;	//JS の sort() の順 (UTF-16 の並び)
};

//大小だけが違う登録済みの code があれば警告を 1 つ (登録は止めない)
std::vector<CaseCollisionWarning> case_collision_warnings(const std::string& code, const std::vector<std::string>& registered);

} // namespace concordia::projects
