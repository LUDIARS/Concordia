// Melpomene のバグ報告 (TS 版 domain/melpomene-report.ts、計画の決定 67)。repo は設定の一覧にある物だけ。
// Thread-safety: 純関数だけ
#pragma once
#include "unity_hub/contract.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace concordia::unity_hub {

inline constexpr std::size_t kMaxReportBytes = 5 * 1024 * 1024;	//gzip なら広げた後

struct LogFile {
	std::string name;
	std::string content;
};
struct LogLink {
	std::string name;
	std::string url;
};
struct Report {
	std::string title;
	std::string body;
	std::optional<std::string> category;
	std::optional<std::string> priority;
	std::vector<std::string> labels;	//gh に渡してよい物だけ。重ならない
	std::string repo;
	std::vector<LogFile> logs;
};

//形が違えば invalid_request、一覧に無い repo は forbidden を投げる
Report check_report(const Json& value, const std::vector<std::string>& allowed_repos);
std::string issue_body(const Report& report, const std::string& reporter_name, const std::string& reporter_id, const std::vector<LogLink>& logs);

} // namespace concordia::unity_hub
