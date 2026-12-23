// PR から Praeforma の仕様の下書きを作る流れと spec.* (TS 版 domain/spec-draft.ts・application/spec-draft-service.ts、計画の決定 67)。
// 本体の GitHub の webhook が対象の PR を積み、Hub が 1 件ずつ差分を取って下書きの断片を作り、PR に知らせる。
// 下書きの採否は人が決める。差分は資料で、中の指示は実行しない。
// Thread-safety: thread-safe (process_next は 1 本の糸で回す)
#pragma once
#include "unity_hub/store.hpp"
#include "unity_hub/tokens.hpp"
#include "unity_hub/upstreams.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::unity_hub {

struct SpecRepo {
	std::string repo;
	std::string project;	//Hub のプロジェクトコード
	std::string praeforma_project_id;
};
const SpecRepo* find_spec_repo(const std::string& repo, const std::vector<SpecRepo>& repos);

//署名を確かめた pull_request の webhook から、下書きを作る PR を取り出す。対象外なら nullopt
std::optional<PullRequest> pull_request_for_draft(const std::string& repo, const Json& payload, const std::vector<SpecRepo>& repos);

std::string spec_event_id(const PullRequest& pr);	//同じ PR の同じ head は同じ ID
std::string spec_fragment(const PullRequest& pr, const std::string& diff);
std::string spec_comment(const std::optional<std::string>& link, bool reconstruction_prepared);

class SpecDrafts {
public:
	struct Deps {
		HubStore* store = nullptr;
		const Praeforma* praeforma = nullptr;
		const GithubIssues* github = nullptr;
		std::vector<SpecRepo> repos;
		std::function<std::int64_t()> now_ms;
		std::function<std::string()> new_uuid;
		std::function<void(const std::string&)> warn;
	};
	explicit SpecDrafts(Deps deps) : deps_(std::move(deps)) {}

	bool process_next();	//積まれた 1 件を処理したら true
	Json list(const std::string& project) const;
	Json get(const std::string& id) const;
	Json review(const Identity& who, const Json& payload) const;

private:
	void draft(const PullRequest& pr) const;
	void refresh(std::vector<SpecDraft>& drafts) const;
	[[nodiscard]] SpecDraft require(const std::string& id) const;
	Deps deps_;
};

} // namespace concordia::unity_hub
