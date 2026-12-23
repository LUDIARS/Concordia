// メソッドの中身 (TS 版 application/{method-router,discord-service,sprint-service,melpomene-service,calliope-service}.ts、計画の決定 67)。
// どれも本人の権限・本人の担当・設定の一覧で絞る。
//   - カリオペの文書は保存済みの物を返すだけ。作り直し (calliope.refresh) は LLM を動かすので持たず、capabilities にも載せない
// Thread-safety: thread-safe
#pragma once
#include "unity_hub/guild_port.hpp"
#include "unity_hub/spec_draft.hpp"
#include "unity_hub/sprint_view.hpp"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace concordia::unity_hub {

class Methods {
public:
	struct Deps {
		std::string guild_id;
		std::vector<std::string> projects;	//Hub のプロジェクトコード
		std::vector<std::string> breviarium_projects;
		std::map<std::string, std::string> actio_users;	//Discord の ID → Actio の ID
		std::vector<std::string> report_repos;
		HubStore* store = nullptr;
		GuildPort* guild = nullptr;
		const ServiceHttp* services = nullptr;
		const NotionBoards* boards = nullptr;
		const ActioSprints* sprints = nullptr;
		const SpecDrafts* specs = nullptr;
		const GithubIssues* github = nullptr;
	};
	explicit Methods(Deps deps) : deps_(std::move(deps)) {}

	//チャンネルの購読を足す (true)・外す
	using Subscribe = std::function<void(const std::string& channel_id, bool on)>;
	//payload の検査から行う。契約の失敗は HubError、ほかは例外のまま
	Json call(const Identity& who, const Subscribe& subscribe, const std::string& method, const Json& payload) const;
	//バグ報告 1 件 (HTTP はログ付き)。{issueUrl, logUrls}
	Json submit_report(const Identity& who, const Json& report) const;
	//購読している人がまだ読めるか。読めないときも確かめられないときも false
	[[nodiscard]] bool can_read(const std::string& user_id, const std::string& channel_id) const;

private:
	Json whoami(const Identity& who) const;
	Json capabilities() const;
	Json list_channels(const std::string& user_id) const;
	void require_access(const std::string& user_id, const std::string& channel_id, bool ChannelAccess::* need, bool ChannelAccess::* also = nullptr) const;
	void require_project(const std::string& project) const;
	Json discord(const Identity& who, const Subscribe& subscribe, const std::string& method, const Json& payload) const;
	Json breviarium(const Json& payload) const;
	Json current_sprint(const std::string& project) const;
	Json update_task(const Identity& who, const Json& payload) const;
	Deps deps_;
};

} // namespace concordia::unity_hub
