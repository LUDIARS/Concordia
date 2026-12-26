// Domain: gen5-flow
// Gen5 ループを回すプロジェクトの設定 CONCORDIA_GEN5_PROJECTS
// (TS 版 src/gen5-flow/domain/project-config.ts の写し、spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-01)。
// 未設定・空は「どのプロジェクトも無効」。値が壊れていれば投げる (黙って無効にしない)。
#pragma once
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::gen5 {

struct ReplayConfig {
	std::string command;
	std::vector<std::string> args;
	std::string cwd;	//絶対パス
	int timeout_minutes = 120;
	bool operator==(const ReplayConfig&) const = default;
};

struct ProjectConfig {
	std::string conflux_project;
	std::string praeforma_project;
	std::vector<std::string> ux_sources;
	std::optional<std::string> actio_assignee;
	std::optional<ReplayConfig> replay;
	bool operator==(const ProjectConfig&) const = default;
};

using ProjectsConfig = std::map<std::string, ProjectConfig>;

inline constexpr const char* kProjectsEnv = "CONCORDIA_GEN5_PROJECTS";

class ProjectsConfigError : public std::invalid_argument {
public:
	using std::invalid_argument::invalid_argument;
};

ProjectsConfig parse_projects_config(const std::optional<std::string>& value);

} // namespace concordia::gen5
