// Domain: http-interface
// HTTP の口 (P1 まで)。
//   GET  /api/health       死活 ({ok, service, version}。/health も同じ答え)
//   GET  /v1/health        起動確認
//   GET  /v1/hub/services  Hub の表 (見る人に合わせて owner 付きの要件を絞る)
//   POST /v1/hub/notify    サービスからの合図 { "service": "<code>" }。読み直すきっかけにだけ使う
//   GET  /v1/control/cards?state=open|closed|all|discarded  管制カード (TS 版と同じ形。owner 付きは見える人にだけ)
//   /v1/staff …  社員名簿 (http/staff_routes.hpp。更新は管理トークン)
//   /v1/admin/line-webhook …  LINE の中継の管理 (http/line_webhook_routes.hpp。更新は管理トークン)
//   /v1/admin/discord-chat-relay …  Discord チャット中継の中継トークン (http/discord_chat_relay_routes.hpp。更新は管理トークン)
//   /v1/push …  Web Push の購読 (http/web_push_routes.hpp。TS 版と同じ入口・Content-Type・Sec-Fetch-Site の守り)
//   GET  /v1/project-codes[/admin|/:code/origin]  project code の登録簿 (http/project_code_routes.hpp。読むだけ)
//   /v1/admin/taskflow-triage・/v1/admin/taskflow-confirmations・GET /v1/taskflow/overview・棚卸しのカードへの答え (http/taskflow_routes.hpp)
//   POST /v1/prs/local/:id/merge|close・/v1/prs/local/direct・POST /v1/revisor/notices・GET /v1/checkouts/lock・GET /v1/service-versions
//        (http/revisor_write_routes.hpp。P7e)
//   GET /v1/testing・POST /v1/testing/claim|release・GET /v1/confirm・POST /v1/confirm/start|ok|ng (http/testing_routes.hpp。P7f)
//   POST /v1/events/service-deployed|release-published|package-updates (http/deploy_routes.hpp。P7g)
//   POST /v1/discord/test-forum/purge-closed  審査の掲示の閉じた投稿の一括削除の受付 (http/test_forum_routes.hpp。P7i)
//   GET|DELETE /v1/privacy/people/:platform/:userId  人ごとの書き出しと削除 (http/privacy_routes.hpp。P7k)
//   GET|PUT /v1/admin/settings・GET /v1/admin/state・/v1/admin/{chat-mute|workspace-roots|…}  設定の登録簿と運転の設定 (http/admin_settings_routes.hpp。P8)
//   /v1/admin/{discord|slack}/…  接続の設定と操作 (http/bot_admin_routes.hpp。P8)
//   /v1/admin/github[/webhook-secret]・PUT /v1/admin/revisor/config  (http/integration_admin_routes.hpp。P8)
//   GET /v1/monitor[/conflicts|/metrics[/session/:id]]・GET /v1/control/sessions・GET /v1/machines  Nexus の観測から作る (http/monitor_routes.hpp。P8)
//   GET /v1/inbox・POST /v1/inbox/:key/read|snooze  受信箱を空で返す (http/inbox_routes.hpp。C11、P8)
//   GET /v1/sessions・/v1/session-logs・/v1/instructions/history・/v1/stat、/v1/io/…  中身を持たない口を空で返す (http/empty_routes.hpp。P8)
//   POST /v1/actio-chat/request  Actio のチャット連携の中継 (http/actio_chat_routes.hpp。P9)
//   GET /v1/control/sprints・/v1/sprint-dialogues …  スプリントの人の判断 (http/sprint_routes.hpp。P9)
//   /v1/discord/private-channels[/:id]  報告用のプライベートチャンネル (http/private_channel_routes.hpp。P9)
//   /v1/bounty …・/v1/admin/bounty …・/v1/projects/public-issues  バグバウンティ (http/bounty_routes.hpp。P9)
//   /v1/management …・/v1/admin/management …・/v1/autonomous-loop/circuit-breaker …  CDGD のマネジメント (http/management_routes.hpp。P9)
//   /v1/harness-rules …・/v1/rules …・/v1/skills …  組織の辞書 (http/dictionary_routes.hpp。P9)
//   /v1/admin/inject-{manuals,sources} …・/v1/use-cases …・/v1/setup・/v1/developer-tools …・/v1/library …・/v1/dictionary …・/v1/nexus/dictionary …
//     差し込みの文・ユースケース・各自の Nexus へ配る辞書 (http/sharing_routes.hpp。P9)
//   /v1/admin/budgets …  Cc 自身の AI の予算 (http/ai_budget_routes.hpp。P9)
//   GET /v1/cost/{overview|timeseries|limit-timeseries|limits/latest}  費用の画面。全員の Nexus の報告の集計 (http/cost_routes.hpp。P9)
//   GET /v1/teams/:id/discussion/messages/:messageId/attachments  議論の投稿の添付 (http/discussion_routes.hpp。P9)
//   /v1/launch-proposals …・/v1/owner-tickets・/v1/owner-device-keys …・POST /v1/instructions/desk-requests  起動の提案 (http/proposal_routes.hpp。P9)
//   /v1/owner-entry …・/v1/remote-owner-entry …  本人の入口 (http/owner_entry_routes.hpp。P9)
//   /v1/admin/reaction-{workflow|mappings|action-policies|skill-workflows} …・/v1/reaction-workflow/migrate-builtin  リアクション操作 (http/reaction_routes.hpp。P9)
//   /v1/director/{cases|issue-signals} …  Director の案件・工程の状態 (http/director_routes.hpp。P9)
//   /v1/admin/cron-jobs …・/v1/admin/cron-jobs-agent-fallback  定時ジョブの一覧と宛先 (http/cron_job_routes.hpp。指令の口は http/instruction_routes.hpp が入口の確認より前で答える)
//   /v1/nexus/loop …・/v1/admin/auto-loop …     各自の Nexus が回すオートループの状態 (http/auto_loop_routes.hpp。計画の決定 87)
//   GET /v1/discord/relay-health  Discord の配達の点検 (http/relay_health_routes.hpp。P9)
//   POST /v1/github/webhook・/v1/github/issue-runs …  GitHub の Issue から作業を始める流れ (http/github_routes.hpp。P9)
//   POST /v1/nexus/hooks・GET /v1/harness/audit  各自の Nexus のフックの記録 (http/hook_log_routes.hpp。P9)
//   GET /v1/event-feed  出来事を 1 本に並べた一覧 (http/event_feed_routes.hpp)
//   POST|GET /v1/nexus/work・GET /v1/work/repos  各自の Nexus が報告する作業 (http/work_routes.hpp。P9)
//   /v1/nexus/settings …  各自の Nexus の設定を、持ち主が認める (http/nexus_settings_routes.hpp。計画の決定 90)
//   GET /v1/nexus/{gate-facts|pr-state}  各自の Nexus の編集ゲートが読む事実 (http/gate_facts_routes.hpp。P9)
//   /v1/admin/worker-tokens … ワーカーに渡すトークン (http/worker_token_routes.hpp)
//   GET /v1/admin/service-states・/v1/admin/review-orders …  離れた所の Revisor の様子と審査の頼み (http/review_order_routes.hpp)
//   /v1/session-runs …・/v1/nexus/session-runs …・/v1/admin/session-runs …  クラウドのセッションで 1 回だけ動かす台帳 (http/session_run_routes.hpp)
//   /v1/nexus/proposals …・/v1/dictionary-proposals …・/v1/shared-memories …  辞書の更新の提案 (http/change_proposal_routes.hpp。P9)
//   /v1/chat/sessions …・GET /v1/chat/requests/:id  動いているセッションとの会話。拠点の持ち主本人だけ (http/session_chat_routes.hpp。P9)
//   /v1/admin/interface-clients …・GET /v1/interfaces/self  CLI と MCP が使うクライアントの鍵 (http/interface_routes.hpp。P9)
//   /v1/chat/assistant …  Web で Cc の AI と話す会話を、自分の Nexus に開いてもらう (http/session_chat_routes.hpp。P9)
//   計画の §5 の表の写さない口  404 not_ported と理由 (http/not_ported_routes.hpp。P8)
//   GET・HEAD のそれ以外の道  Web の画面 (web/static_site.hpp。CONCORDIA_WEB_DIST があるとき。P8)
//   GET /loops・/v1/loops[/:workflow/:key]  ワークフローのループを見る画面と口。読むだけ (http/loops_routes.hpp。P9)
//   GET  /v1/gen5/projects/:code/status  Gen5 の 8 ステップの状態・関係するサービス・Actio のタスク (読むだけ。源の失敗は 200 のまま error に)
// 見る人は要求ごとに Access (http/access.hpp) が決めて RequestContext で渡す。handle(request) だけを呼ぶと
// ViewerResolver (既定は誰でもない人) で決める (テスト用)。
#pragma once
#include "config/mode.hpp"
#include "control_cards/repository.hpp"
#include "federation/task_ledger.hpp"
#include "gen5/status_service.hpp"
#include "hub/hub_board.hpp"
#include "hub/hub_config.hpp"
#include "hub/notify_throttle.hpp"
#include "http/access.hpp"
#include "http/actio_chat_routes.hpp"
#include "http/auto_loop_routes.hpp"
#include "http/nexus_settings_routes.hpp"
#include "http/event_feed_routes.hpp"
#include "http/hook_log_routes.hpp"
#include "http/admin_settings_routes.hpp"
#include "http/bot_admin_routes.hpp"
#include "http/bounty_routes.hpp"
#include "http/change_proposal_routes.hpp"
#include "http/private_channel_routes.hpp"
#include "http/integration_admin_routes.hpp"
#include "http/discord_chat_relay_routes.hpp"
#include "http/federation_routes.hpp"
#include "http/cost_routes.hpp"
#include "http/relay_health_routes.hpp"
#include "http/github_routes.hpp"
#include "http/line_webhook_routes.hpp"
#include "http/monitor_routes.hpp"
#include "http/nexus_routes.hpp"
#include "http/cron_job_routes.hpp"
#include "http/director_routes.hpp"
#include "http/org_routes.hpp"
#include "http/owner_entry_routes.hpp"
#include "http/proposal_routes.hpp"
#include "http/reaction_routes.hpp"
#include "http/service_status_routes.hpp"
#include "http/session_chat_routes.hpp"
#include "http/review_order_routes.hpp"
#include "http/session_run_routes.hpp"
#include "http/worker_token_routes.hpp"
#include "http/pr_routes.hpp"
#include "http/project_code_routes.hpp"
#include "http/project_code_write_routes.hpp"
#include "http/daily_goal_routes.hpp"
#include "http/deploy_routes.hpp"
#include "http/ai_budget_routes.hpp"
#include "http/dictionary_routes.hpp"
#include "http/discussion_routes.hpp"
#include "http/knowledge_routes.hpp"
#include "http/desk_routes.hpp"
#include "http/instructions_routes.hpp"
#include "http/session_routes.hpp"
#include "http/revisor_write_routes.hpp"
#include "http/management_routes.hpp"
#include "http/sharing_routes.hpp"
#include "http/sprint_routes.hpp"
#include "http/staff_routes.hpp"
#include "http/taskflow_routes.hpp"
#include "http/inbox_routes.hpp"
#include "http/interface_routes.hpp"
#include "http/not_ported_routes.hpp"
#include "http/privacy_routes.hpp"
#include "web/static_site.hpp"
#include "http/test_forum_routes.hpp"
#include "http/testing_routes.hpp"
#include "http/web_push_routes.hpp"
#include "http/gate_facts_routes.hpp"
#include "http/loops_routes.hpp"
#include "http/work_routes.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

namespace concordia::http {

using ViewerResolver = std::function<hub::Viewer(const lapilli::http::ServerRequest&)>;

struct RouteDeps {
	config::ModeDecision mode;
	hub::HubBoard* board = nullptr;
	hub::NotifyThrottle* throttle = nullptr;
	//合図を受けたサービスを読み直す
	std::function<void(const std::string& code)> refresh;
	std::function<std::int64_t()> clock;
	ViewerResolver viewer;
	//サービスの code → 合図に要る鍵 (hub config の tokenEnv から)。鍵のないサービスは合図を受けない
	std::map<std::string, std::string> notify_tokens;
	std::size_t hub_services = 0;
	std::string service_version = "unknown";	//死活の応答が名乗る版 (app::running_version)
	//管制カード (DB)。無ければ /v1/control/cards は 503
	control_cards::ControlCardRepository* cards = nullptr;
	//Gen5 の状態。無ければ /v1/gen5/... は 503
	const gen5::StatusService* gen5 = nullptr;
	//管制のタスク台帳。無ければ /v1/federation/tasks は 503
	federation::TaskLedger* tasks = nullptr;
	//社員名簿。repo が無ければ /v1/staff は 503
	StaffRouteDeps staff;
	//拠点の登録簿。sites が無ければ /v1/federation は 503
	FederationSiteRouteDeps federation_sites;
	//Nexus の観測とカード。sites が無ければ受ける口は 503
	NexusRouteDeps nexus;
	HookLogRouteDeps hook_log;	//各自の Nexus のフックの記録 (決定 71)
	EventFeedRouteDeps event_feed;	//出来事の一覧。CONCORDIA_EVENT_FEED=1 のときだけ
	WorkRouteDeps work;	//各自の Nexus が報告する作業 (決定 71)
	GateFactsRouteDeps gate_facts;	//各自の Nexus の編集ゲートが読む事実 (決定 88)
	WorkerTokenRouteDeps worker_tokens;	//ワーカーに渡すトークン。CONCORDIA_WORKER_GATE_URL のときだけ
	ReviewOrderRouteDeps review_orders;	//離れた所の Revisor の様子と審査の頼み。どちらも旗を入れた時だけ
	SessionRunRouteDeps session_runs;	//クラウドのセッションで 1 回だけ動かす台帳。CONCORDIA_SESSION_RUNS=1 のときだけ
	SessionChatRouteDeps session_chat;	//動いているセッションとの会話 (決定 83)。relay が無ければ 503
	ChangeProposalRouteDeps change_proposals;	//Nexus からの辞書の更新の提案 (決定 71)
	MonitorRouteDeps monitor;
	OrgRouteDeps org;
	DictionaryRouteDeps dictionary;	//ルールとスキルの辞書 (P9)
	SharingRouteDeps sharing;	//差し込みの文・ユースケース・各自へ配る辞書 (P9)
	ActioChatRouteDeps actio_chat;
	SprintRouteDeps sprints;
	BountyRouteDeps bounty;	//バグバウンティ (P9)
	AiBudgetRouteDeps ai_budget;	//Cc 自身の AI の予算 (P9)
	InterfaceRouteDeps interfaces;	//クライアントの鍵 (P9)
	DailyGoalRouteDeps daily_goals;	//デイリーゴール (P9)
	DiscussionRouteDeps discussion;	//チームの議論の添付 (P9)
	KnowledgeRouteDeps knowledge;	//ナレッジフロー (計画の決定 71)
	ProposalRouteDeps proposals;	//起動の提案 (P9)
	ReactionRouteDeps reactions;	//リアクション操作の設定。CONCORDIA_REACTIONS=1 で書ける
	CronJobRouteDeps cron_jobs;	//定時ジョブの宛先。CONCORDIA_CRON_AGENTS=1 で書ける
	DirectorRouteDeps director;	//Director の記録と判定。CONCORDIA_DIRECTOR=1 で書ける
	OwnerEntryRouteDeps owner_entry;	//本人の入口 (P9)
	PrivateChannelRouteDeps private_channels;
	RelayHealthRouteDeps relay_health;	//Discord の配達の点検 (P9)
	AutoLoopRouteDeps auto_loop;	//各自の Nexus が回すオートループの状態。受けるのは CONCORDIA_NEXUS_LOOP=1 のときだけ (決定 87)
	NexusSettingsRouteDeps nexus_settings;	//各自の Nexus の設定を認める。受けるのも認めるのも CONCORDIA_NEXUS_SETTINGS=1 のときだけ (決定 90)
	LoopRouteDeps loops;	//ワークフローのループの見える化。CONCORDIA_LOOPS=1 のときだけ (決定 89)
	GithubRouteDeps github;	//GitHub の Issue から作業を始める流れ (P9)
	ManagementRouteDeps management;
	ServiceStatusRouteDeps service_status;
	//LINE の中継の管理。settings が無ければ /v1/admin/line-webhook は 503
	LineWebhookAdminDeps line_webhook;
	//Discord チャット中継の管理。settings が無ければ /v1/admin/discord-chat-relay は 503
	DiscordChatRelayAdminDeps discord_chat_relay;
	//Web Push の購読。repo が無ければ /v1/push は 503
	WebPushRouteDeps web_push;
	//project code の登録簿。repo が無ければ /v1/project-codes は 503
	ProjectCodeRouteDeps project_codes;
	ProjectCodeWriteDeps project_code_write;
	//Actio の棚卸し・確認チェックシート・一覧 (P7c)。無ければ棚卸しは 404 / 409、一覧は 503
	TaskflowRouteDeps taskflow;
	//GitHub PR のキューと Revisor local PR の読み口 (P7d)
	PrRouteDeps prs;
	//local PR のマージ・取り下げ・直指定の提出・Revisor の知らせ・チェックアウトの錠・サービスの版 (P7e)
	RevisorWriteRouteDeps revisor_write;
	//試験の占有と確認 (P7f)。claims / confirm が無ければ /v1/testing・/v1/confirm は生やさない
	TestingRouteDeps testing;
	//配備とリリースの知らせ (P7g)。enabled でなければ 503
	DeployRouteDeps deploy;
	//依頼窓口と管制カードの人の捌き (P7h)。service が無ければ /v1/desk は生やさない
	DeskRouteDeps desk;
	//審査の掲示の運用 (P7i)。enabled でなければ 503
	TestForumRouteDeps test_forum;
	//人ごとの個人データ (P7k)。enabled でなければ 503
	PrivacyRouteDeps privacy;
	//設定の登録簿と運転の設定 (P8)。tables が無ければ 503
	AdminSettingsDeps admin_settings;
	//Discord・Slack の接続の設定と操作 (P8)
	BotAdminDeps bot_admin;
	//GitHub Issue ワークフローの設定と Revisor の token の保存 (P8)
	IntegrationAdminDeps integration_admin;
	//Web の画面 (P8)。null なら配らない (どの道も今まで通り 404)
	const web::StaticSite* web = nullptr;

	//外部エージェント宛て指令キュー。repo が無ければ /v1/instructions は生やさない (CONCORDIA_INSTRUCTIONS=1)
	MuseInstructionRouteDeps instructions;
	//Lictor の会話状況リレーの受け口。repo が無ければ /v1/sessions 等は生やさない (CONCORDIA_SESSIONS=1)
	SessionRouteDeps sessions;
};

class Routes {
public:
	explicit Routes(RouteDeps deps);
	lapilli::http::ServerResponse handle(const lapilli::http::ServerRequest& request) const;
	lapilli::http::ServerResponse handle(const lapilli::http::ServerRequest& request, const RequestContext& context) const;

private:
	lapilli::http::ServerResponse dispatch(const lapilli::http::ServerRequest& request, const RequestContext& context) const;
	lapilli::http::ServerResponse notify(const lapilli::http::ServerRequest& request) const;
	lapilli::http::ServerResponse list_cards(const lapilli::http::ServerRequest& request, const RequestContext& context) const;
	lapilli::http::ServerResponse gen5_status(const lapilli::http::ServerRequest& request) const;
	lapilli::http::ServerResponse federation_tasks(const lapilli::http::ServerRequest& request, const RequestContext& context) const;
	RouteDeps deps_;
};

//カード 1 枚の JSON (TS 版 ControlCard と同じ列名)
lapilli::Json card_json(const control_cards::ControlCard& card);

///v1/gen5/projects/<code>/status の <code> (percent を戻した値)。形が違えば nullopt
std::optional<std::string> gen5_status_code(std::string_view path);

//誰でもない人 (handle(request) の既定)
hub::Viewer anonymous_viewer(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
