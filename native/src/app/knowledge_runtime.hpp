// Domain: runtime-orchestration
// ナレッジフローとナレッジ検索の組み立てと寿命 (TS 版 src/knowledge-flow/local-worker.ts・src/knowledge-search/runtime.ts と、
// src/bootstrap/core.ts・src/discord/bot.ts・src/slack/bot.ts の配線。計画の決定 71、P9-13)
//   - ナレッジフロー (CONCORDIA_KNOWLEDGE_FLOW=1): 受付 → 本文の取得 → 裏付けの検索 → 評価 → 人のレビュー → 採用資料の配達
//   - ナレッジ検索 (CONCORDIA_KNOWLEDGE_SEARCH=1): Slack の質問に答え、文書にタグを付ける
//   - Slack の受付は記録できてから ack する。できなければ Slack の送り直しに任せる
// Thread-safety: on_dispatch は Gateway の糸、口は HTTP の糸から呼んでよい。start・stop は 1 本の糸から
#pragma once
#include "actio/runtime.hpp"
#include "federation/task_ledger.hpp"
#include "http/knowledge_routes.hpp"
#include "http/slow_lane.hpp"
#include "knowledge/delivery.hpp"
#include "knowledge/fetch.hpp"
#include "knowledge/intake.hpp"
#include "knowledge/worker.hpp"
#include "knowledge_search/service.hpp"
#include "knowledge_search/slack.hpp"
#include "notify/discord_gateway_session.hpp"
#include "projects/registry.hpp"
#include "shared/periodic.hpp"
#include "slack/runtime.hpp"
#include "staff/authorization.hpp"
#include "thinking/desk.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace concordia::app {

struct KnowledgeRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;
	bool flow = false;
	bool search = false;
	std::shared_ptr<const notify::DiscordRest> discord;	//本社の Bot。無ければ Discord では受け付けない
	std::string guild_id;
	slack::Runtime* slack = nullptr;	//無ければ Slack では受け付けない
	std::set<std::string> slack_scopes;	//CC_KNOWLEDGE_SLACK_SCOPES
	std::function<bool(staff::Platform, const std::string& user_id, staff::StaffCapability)> allowed;
	thinking::Desk* desk = nullptr;	//考える仕事を頼む口
	actio::Runtime* actio = nullptr;
	const projects::ProjectCodesRepository* projects = nullptr;
	federation::TaskLedger* ledger = nullptr;	//「セッションを起動して試す」の積み先
	std::string trial_project = "Cc";	//CONCORDIA_KNOWLEDGE_TRIAL_PROJECT
	std::optional<std::string> notion_token;
	std::string memoria_url;
	knowledge::Fetch fetch;	//Notion と Memoria
	std::function<void(const std::string&)> log;
};

class KnowledgeRuntime {
public:
	//表を整える。DB の失敗は例外
	explicit KnowledgeRuntime(KnowledgeRuntimeDeps deps);
	~KnowledgeRuntime() { stop(); }
	KnowledgeRuntime(const KnowledgeRuntime&) = delete;
	KnowledgeRuntime& operator=(const KnowledgeRuntime&) = delete;

	[[nodiscard]] http::KnowledgeRouteDeps routes();
	[[nodiscard]] bool active() const { return deps_.flow || deps_.search; }
	[[nodiscard]] bool on_discord() const { return discord_ != nullptr; }
	[[nodiscard]] std::string describe() const;
	//ナレッジフローが受け持つ投稿・リアクションなら受けて true (ほかの受け口へ回さない)
	bool on_dispatch(const notify::GatewayDispatch& dispatch);

	void start();
	//頼む口を先に止めておくと、答えを待っている検索にも、できなかったと返してから終わる。委託しているときは返さず、次の起動で続ける
	void stop();

private:
	void on_slack(const slack::EventEnvelope& envelope);
	void on_slack_event(const slack::EventEnvelope& envelope);
	void deliver();
	[[nodiscard]] knowledge::TaskPorts task_ports() const;
	std::string submit_trial(const std::string& prompt) const;
	std::optional<std::string> slack_bot_user();
	[[nodiscard]] knowledge_search::SlackDeps search_deps();

	KnowledgeRuntimeDeps deps_;
	std::atomic<bool> stopping_{false};
	org::Store store_;
	org::Clock clock_;
	std::unique_ptr<discussion::NotionReader> notion_;
	std::unique_ptr<knowledge::Worker> worker_;
	std::unique_ptr<knowledge::DiscordIntake> discord_;
	knowledge::SlackIntakeDeps slack_intake_;
	std::unique_ptr<knowledge_search::Service> search_;
	std::mutex bot_mutex_;
	std::optional<std::string> slack_bot_;
	std::unique_ptr<http::SlowLane> intake_;	//受け取った順に記録する
	std::unique_ptr<http::SlowLane> answers_;	//検索 (まとめは search_ の advance が受け取る)
	std::vector<std::unique_ptr<shared::Periodic>> periodics_;
};

} // namespace concordia::app
