// Hub が頼る外の口: 兄弟サービス (Breviarium・Praeforma) の loopback HTTP、Notion、gh、Actio のスプリント
// (TS 版 adapters/{service-http,praeforma-specs,notion-boards,github-cli,actio-sprints}.ts と domain/notion-board.ts、計画の決定 67)。
// 失敗は契約の誤り (HubError) にし、上流の本文や鍵を文言に出さない。
// Thread-safety: thread-safe (設定のほかに状態を持たない)
#pragma once
#include "actio/binding.hpp"
#include "actio/task_client.hpp"
#include "excubitor/client.hpp"
#include "pr/gh.hpp"
#include "unity_hub/contract.hpp"

#include <lapilli/http/client.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::unity_hub {

using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

//ポートは Excubitor の観測値か catalog から毎回引く
class ServiceHttp {
public:
	using Find = std::function<std::optional<excubitor::Service>(const std::string& code)>;
	ServiceHttp(Find find, Fetch fetch) : find_(std::move(find)), fetch_(std::move(fetch)) {}

	Json get(const std::string& service, const std::string& path) const { return request(service, "GET", path, std::nullopt, std::chrono::seconds(30)); }
	Json post(const std::string& service, const std::string& path, const Json& body, std::chrono::milliseconds timeout = std::chrono::seconds(30)) const {
		return request(service, "POST", path, body, timeout);
	}

private:
	Json request(const std::string& service, const std::string& method, const std::string& path, const std::optional<Json>& body, std::chrono::milliseconds timeout) const;
	Find find_;
	Fetch fetch_;
};

struct Reconstruction {
	std::string id;
	std::size_t changes = 0;
};

class Praeforma {
public:
	Praeforma(const ServiceHttp& http, std::optional<std::string> web_url) : http_(http), web_url_(std::move(web_url)) {}

	//同じ source_event_id なら同じ断片が返る
	std::string create_fragment(const std::string& project_id, const std::string& content, const std::string& source_event_id) const;
	std::optional<Reconstruction> request_reconstruction(const std::string& project_id) const;	//作れなければ nullopt
	std::map<std::string, std::string> fragment_states(const std::string& project_id) const;	//断片の ID → pending・integrated・rejected
	std::optional<Reconstruction> pending_reconstruction(const std::string& project_id) const;
	void decide(const std::string& project_id, const std::string& reconstruction_id, const Json& decision) const;
	[[nodiscard]] std::optional<std::string> link_for(const std::string& project_id) const;	//公開の場所が決まっていなければ nullopt

private:
	const ServiceHttp& http_;
	std::optional<std::string> web_url_;
};

struct NotionBoard {
	std::string id;
	std::string name;
	std::string data_source_id;
	std::string credential_key;	//鍵は環境変数 CC_NOTION_TOKEN_<KEY>
	std::string title_property;
	std::string status_property;
	std::string status_type;	//status か select
	std::optional<std::string> assignees_property;
	std::optional<std::string> due_property;
};

class NotionBoards {
public:
	using Env = std::function<std::optional<std::string>(const std::string& name)>;
	NotionBoards(std::vector<NotionBoard> boards, Env env, Fetch fetch) : boards_(std::move(boards)), env_(std::move(env)), fetch_(std::move(fetch)) {}

	[[nodiscard]] const std::vector<NotionBoard>& boards() const { return boards_; }
	//payload はどれも check_payload を通った物
	Json query(const Json& payload) const;
	Json update(const Json& payload) const;
	Json create(const Json& payload) const;

private:
	[[nodiscard]] const NotionBoard& board_of(const Json& payload) const;
	Json call(const NotionBoard& board, const std::string& method, const std::string& path, const std::optional<Json>& body) const;
	std::vector<NotionBoard> boards_;
	Env env_;
	Fetch fetch_;
};

class GithubIssues {
public:
	explicit GithubIssues(pr::GhRun run) : run_(std::move(run)) {}

	//ラベルが無くて断られたらラベル無しでもう一度だけ試す。Issue の URL を返す
	std::string create_issue(const std::string& repo, const std::string& title, const std::string& body, const std::vector<std::string>& labels) const;
	void comment_on_pull_request(const std::string& repo, std::int64_t number, const std::string& body) const;
	std::string pull_request_diff(const std::string& repo, std::int64_t number) const;

private:
	pr::GhRun run_;
};

struct ActiveSprint {
	struct Progress {
		double total = 0;
		std::map<std::string, double> by_status;
	};
	std::string id;
	std::string name;
	std::optional<std::string> goal;
	std::string starts_on;	//YYYY-MM-DD
	std::string ends_on;
	Progress all;
	Progress project;
};
struct SprintState {
	std::string generated_at;
	std::optional<ActiveSprint> sprint;	//最初に進行中のスプリントを持つチームの物
};
struct SprintTask {
	std::string id;
	std::string title;
	std::string status;
	std::optional<std::string> assignee;
	std::optional<std::string> due;
};
struct SprintTaskOwner {
	std::string project;	//Hub のプロジェクトコード
	std::optional<std::string> assignee;
};

class ActioSprints {
public:
	using BindingOf = std::function<std::optional<actio::Binding>(const std::string& project)>;
	ActioSprints(actio::ActioRequest request, BindingOf binding_of, std::vector<std::string> projects, std::optional<std::string> web_url)
		: request_(std::move(request)), binding_of_(std::move(binding_of)), projects_(std::move(projects)), web_url_(std::move(web_url)) {}

	SprintState current(const std::string& project) const;
	std::vector<SprintTask> tasks(const std::string& project, const std::string& sprint_id) const;
	std::optional<SprintTaskOwner> find_task(const std::string& task_id) const;	//設定したプロジェクトのどれにも無ければ nullopt
	void set_status(const std::string& project, const std::string& task_id, const std::string& status) const;
	[[nodiscard]] std::optional<std::string> task_url(const std::string& task_id) const;

private:
	[[nodiscard]] actio::Binding binding(const std::string& project) const;
	actio::ActioRequest request_;
	BindingOf binding_of_;
	std::vector<std::string> projects_;
	std::optional<std::string> web_url_;
};

} // namespace concordia::unity_hub
