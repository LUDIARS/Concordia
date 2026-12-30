// Domain: github-issue-workflow
// GitHub の読み書きと枝の送り出し (TS 版 src/github/gh-cli.ts と branch-push.ts。計画の P9-16)。
// GitHub は gh CLI だけで読み書きし、Cc は GitHub のトークンを持たない。枝は素の git push でなく `revisor push` で送る (認めるのは Revisor)。
// 本文は引数に書かず、使い捨てのファイルで渡す。
// Thread-safety: thread-safe
#pragma once
#include "pr/gh.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::github_issues {

struct GhIssue {
	std::int64_t number = 0;
	std::string title;
	std::string body;
	std::string url;
	std::vector<std::string> labels;
	std::string author;
};

struct NewPullRequest {
	std::string repo_origin;
	std::string head;
	std::string base;
	std::string title;
	std::string body;
};

class Gateway {
public:
	explicit Gateway(pr::GhRun run) : run_(std::move(run)) {}
	//開いている Issue のうちラベルの付いた物 (50 件まで)。失敗は投げる
	[[nodiscard]] std::vector<GhIssue> labeled_issues(const std::string& repo_origin, const std::string& label) const;
	//そのラベルを最後に付けた人。分からなければ nullopt
	[[nodiscard]] std::optional<std::string> label_actor(const std::string& repo_origin, std::int64_t issue_number, const std::string& label) const;
	void comment(const std::string& repo_origin, std::int64_t issue_number, const std::string& body) const;
	[[nodiscard]] std::string create_pull_request(const NewPullRequest& input) const;	//PR の URL
	[[nodiscard]] std::optional<std::string> pull_request_by_head(const std::string& repo_origin, const std::string& head) const { return pr::find_pull_request_by_head(run_, repo_origin, head); }

private:
	pr::GhRun run_;
};

//argv を cwd で走らせる。失敗は投げる
using Exec = std::function<void(const std::vector<std::string>& argv, const std::string& cwd)>;
Exec process_exec();
//revisor_cwd は Excubitor の catalog にある Revisor の場所。無ければ別の道へ逃げずに投げる
void push_branch(const Exec& exec, const std::optional<std::string>& revisor_cwd, const std::string& repo_path, const std::string& branch, const std::string& actor);

} // namespace concordia::github_issues
