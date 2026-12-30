// Domain: github-issue-workflow
// run の台帳・受けた配送の記録・見かけた login の名簿 (TS 版 src/db/github-issue-runs-repo.ts・github-actors-repo.ts。計画の P9-16)。
// 表は TS 版と同じ (移行 89・90・94・96 の後の形)。1 つの Issue に run は 1 本で、二重に受けても表の一意の制約が弾く。
// Thread-safety: thread-safe
#pragma once
#include "github_issues/domain.hpp"
#include "org/store.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::github_issues {

void ensure_schema(lapilli::sqlite::Database& db);

struct RunPatch {
	std::optional<std::string> status;
	std::optional<std::optional<std::string>> detail;	//内側の nullopt は NULL
	std::optional<std::string> delegation_run_id;
	std::optional<std::string> local_pr_id;
	std::optional<std::string> github_pr_url;
};

class Store {
public:
	Store(lapilli::sqlite::Database db, org::Clock clock);

	//同じ Issue の run がもうあれば作らずに nullopt。状態は queued で作る
	std::optional<Run> create(const Trigger& trigger, const projects::ProjectCodeRow& project);
	std::optional<Run> find(const std::string& id);
	std::optional<Run> find_by_issue(const std::string& repo_origin, std::int64_t issue_number, const std::string& label);
	//新しい順。statuses が空なら全部
	std::vector<Run> list(const std::vector<std::string>& statuses, std::int64_t limit);
	//今の状態が expected のときだけ書く (expected が空ならいつでも)。書けたら後の行
	std::optional<Run> update(const std::string& id, const std::string& expected, const RunPatch& patch);
	bool remove(const std::string& id);

	//新しい配送なら控えて true
	bool mark_delivery(const std::string& delivery_id, const std::string& event);
	std::int64_t prune_deliveries(std::int64_t older_than_ms);

	//ラベルを付けた人・起票した人を控える。権限の意味は持たない。空の login は控えない
	void touch_actor(const std::string& login, const char* kind, const std::string& repo_origin, std::int64_t issue_number);

	[[nodiscard]] std::int64_t now() const { return clock_.now_ms(); }
	[[nodiscard]] std::string new_uuid() const { return clock_.new_uuid(); }

private:
	org::Store store_;
	org::Clock clock_;
};

} // namespace concordia::github_issues
