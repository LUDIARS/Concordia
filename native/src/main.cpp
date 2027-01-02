// Domain: runtime-orchestration
// Concordia (C++ 版) の入口。
// 動作モードを確かめ、Hub の設定を読み、HTTP の口と Hub の読み取りを始める。
// 本番の Concordia と入れ替える作業 (P10) は人の指示を待つ。ここでは起動の形だけを用意する。
#include "admin/admin_settings.hpp"
#include "app/bot_switch.hpp"
#include "ana/surface/routes.hpp"
#include "ana/surface/views.hpp"
#include "app/desk_runtime.hpp"
#include "agent_instructions/repository.hpp"
#include "app/health.hpp"
#include "app/retention_runtime.hpp"
#include "app/bounty_runtime.hpp"
#include "app/private_rooms_runtime.hpp"
#include "app/work_budget_runtime.hpp"
#include "app/auto_loop_runtime.hpp"
#include "app/nexus_settings_runtime.hpp"
#include "app/session_run_runtime.hpp"
#include "app/event_feed_runtime.hpp"
#include "app/loops_runtime.hpp"
#include "app/daily_goal_runtime.hpp"
#include "app/discussion_runtime.hpp"
#include "app/knowledge_runtime.hpp"
#include "app/proposal_runtime.hpp"
#include "app/sharing_runtime.hpp"
#include "app/gate_facts_runtime.hpp"
#include "app/state_mirror_runtime.hpp"
#include "control_view/board.hpp"
#include "app/thinking_runtime.hpp"
#include "app/cernere_link.hpp"
#include "app/cron_runtime.hpp"
#include "app/director_runtime.hpp"
#include "app/reaction_runtime.hpp"
#include "app/management_runtime.hpp"
#include "app/relay_health_runtime.hpp"
#include "app/github_issue_runtime.hpp"
#include "app/nexus_inbound.hpp"
#include "app/nexus_usage.hpp"
#include "app/session_chat_runtime.hpp"
#include "chat_relay/runtime.hpp"
#include "config/env.hpp"
#include "config/local_secrets.hpp"
#include "config/mode.hpp"
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"
#include "dictionary/rules.hpp"
#include "dictionary/skills.hpp"
#include "excubitor/client.hpp"
#include "excubitor/service_port.hpp"
#include "chain/runtime.hpp"
#include "chain/worker_listen.hpp"
#include "chain/screen_chains.hpp"
#include "checkouts/lock.hpp"
#include "conflux/merge_return.hpp"
#include "federation/ledger_distributor.hpp"
#include "federation/runtime.hpp"
#include "federation_join/runtime.hpp"
#include "federation_join/owner_view.hpp"
#include "control_cards/reminder.hpp"
#include "cron/sources.hpp"
#include "deploy/checkout_deploy.hpp"
#include "deploy/notice_desk.hpp"
#include "deploy/runtime.hpp"
#include "deploy/subsidiary_targets.hpp"
#include "notify/discord_config.hpp"
#include "notify/discord_commands.hpp"
#include "notify/release_commands.hpp"
#include "notify/discord_gateway.hpp"
#include "notify/discord_interactions.hpp"
#include "notify/discord_rest.hpp"
#include "notify/status_channel.hpp"
#include "notify/review_report_receipts.hpp"
#include "retention/policy.hpp"
#include "web/static_site.hpp"
#include "notify/test_forum_discord.hpp"
#include "notify/test_forum_interaction.hpp"
#include "notify/test_forum_sync.hpp"
#include "notify/test_surfaces.hpp"
#include "pr/test_workflow.hpp"
#include "service_status/client.hpp"
#include "settings/bot_config.hpp"
#include "settings/config_tables.hpp"
#include "service_status/publisher.hpp"
#include "slack/runtime.hpp"
#include "shared/periodic.hpp"
#include "nexus/answers.hpp"
#include "nexus/intake.hpp"
#include "org/registry.hpp"
#include "projects/registry.hpp"
#include "pr/channel.hpp"
#include "pr/commands.hpp"
#include "pr/gh.hpp"
#include "pr/records.hpp"
#include "pr/revisor.hpp"
#include "pr/revisor_config.hpp"
#include "pr/notices.hpp"
#include "pr/revisor_work.hpp"
#include "pr/revisor_write.hpp"
#include "pr/submission.hpp"
#include "sessions/repository.hpp"
#include "shared/repo_origin.hpp"
#include "pr/sync.hpp"
#include "shared/secret_box.hpp"
#include "actio/runtime.hpp"
#include "actio/task_client.hpp"
#include "gen5/actio_tasks.hpp"
#include "gen5/conflux_client.hpp"
#include "gen5/driver_runtime.hpp"
#include "gen5/excubitor_services.hpp"
#include "gen5/project_config.hpp"
#include "gen5/sqlite_sources.hpp"
#include "gen5/status_service.hpp"
#include "sprints/delivery.hpp"
#include "sprints/input.hpp"
#include "taskflow/overview.hpp"
#include "taskflow/repository.hpp"
#include "taskflow/runtime.hpp"
#include "teams/commands.hpp"
#include "teams/runtime.hpp"
#include "http/local_operator.hpp"
#include "http/access.hpp"
#include "http/deploy_routes.hpp"
#include "http/local_names.hpp"
#include "http/login_door.hpp"
#include "http/revisor_write_routes.hpp"
#include "http/loop_call.hpp"
#include "http/routes.hpp"
#include "http/slow_lane.hpp"
#include "http/testing_routes.hpp"
#include "http/ws_server.hpp"
#include "line_webhook/runtime.hpp"
#include "hub/hub_board.hpp"
#include "hub/hub_card_sink.hpp"
#include "hub/hub_config.hpp"
#include "hub/hub_reader.hpp"
#include "hub/notify_throttle.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"
#include "release/confirm.hpp"
#include "review_relay/ledger.hpp"
#include "staff/authorization.hpp"
#include "staff/owner_principal.hpp"
#include "staff/repository.hpp"
#include "web_sso/admin_actor.hpp"
#include "web_sso/config.hpp"
#include "web_sso/project_channel.hpp"
#include "web_sso/session.hpp"
#include "web_push/reminder_fanout.hpp"
#include "web_push/runtime.hpp"
#include "worker_gate/runtime.hpp"
#include "custom_frontend/ana_workflows.hpp"
#include "custom_frontend/runtime.hpp"
#include "declarative_ui/runtime.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <functional>
#include <algorithm>
#include <iostream>
#include <memory>
#include <regex>
#include <set>

int main(int argc, char** argv) {
	using namespace concordia;
	config::ParentEnv env;
	//前の版はこの変数でワーカーになれた。今は別のプログラム (concordia-worker) なので、気付かずに管制として動かない
	if (env.get("CONCORDIA_ROLE")) {
		std::cerr << "concordia: CONCORDIA_ROLE is gone: run concordia-worker for a worker, and set CONCORDIA_WORKER_LISTEN on the control\n";
		return 2;
	}
	config::ModeDecision mode;
	try {
		mode = config::resolve_mode(env);
	} catch (const config::ModeError& error) {
		std::cerr << "concordia: refused to start (" << config::mode_error_code_name(error.code()) << "): " << error.what() << "\n";
		return 2;
	}

	try {
		if (env.prepare(argc, argv)) return 0;
	} catch (...) {
		std::cerr << "concordia: private key storage unavailable or inconsistent, check ownership, lock, configuration and backups\n";
		return 2;
	}

	hub::HubConfig hub_config;
	try {
		if (const auto path = env.get("CONCORDIA_HUB_CONFIG")) {
			hub_config = hub::load_hub_config_file(*path, config::take_secret_env);
		}
	} catch (const hub::HubConfigError& error) {
		std::cerr << "concordia: hub config: " << error.what() << "\n";
		return 2;
	}

	const std::string host = env.get("CONCORDIA_HOST").value_or("127.0.0.1");
	if (!app::is_loopback_host(host)) {
		std::cerr << "concordia: CONCORDIA_HOST must be a loopback address (internal API)\n";
		return 2;
	}
	//人の認証 (P5)。公開ホストを有効にしたのに Cernere の情報が欠けていれば起動しない (素通しで開けない)
	std::optional<web_sso::WebSsoConfig> sso_config;
	try {
		sso_config = web_sso::read_web_sso_config(env);
	} catch (const web_sso::WebSsoConfigError& error) {
		std::cerr << "concordia: web sso: " << error.what() << "\n";
		return 2;
	}
	std::unique_ptr<web_sso::CernereProjectChannel> sso_channel;
	std::unique_ptr<web_sso::EnterpriseSessionClient> sso_client;
	std::unique_ptr<web_sso::CernereLink> sso_link;	//資格情報を手で置かないとき。管理者のログインでつながる
	if (sso_config && sso_config->auto_link) {
		sso_link = app::open_cernere_link(env, *sso_config);
		if (!sso_link) return 2;
	} else if (sso_config) {
		web_sso::ProjectChannelOptions channel_options;
		channel_options.cernere_url = sso_config->cernere_url;
		channel_options.client_id = sso_config->client_id;
		channel_options.client_secret = sso_config->client_secret;
		sso_channel = std::make_unique<web_sso::CernereProjectChannel>(std::move(channel_options));
		sso_client = std::make_unique<web_sso::EnterpriseSessionClient>(*sso_channel);
		std::cerr << "concordia: public host " << sso_config->public_host << " is gated by Cernere SSO (owner / admin only)\n";
	}
	http::AccessOptions access_options;
	access_options.sso = sso_config;
	access_options.client = sso_link ? static_cast<web_sso::SessionClient*>(sso_link.get()) : sso_client.get();
	//管理トークンは取り出したら env から消す (TS 版 admin-token-env.ts と同じ)
	access_options.admin_token = env.take(web_sso::kAdminTokenEnv);
	if (const auto view = env.get("CONCORDIA_CERNERE_JOIN_VIEW"); view && sso_link && mode.mode == config::Mode::org &&
		env.get("CONCORDIA_FEDERATION_ENTRANCE_URL")) {
		access_options.join_view = [link = sso_link.get(), view = *view, screen = env.get("CONCORDIA_CERNERE_SCREEN_APPROVAL").value_or("")](
										 const web_sso::EnterpriseSession& who) {
			return link->is_linker(who.user_id) && federation_join::owner_view(screen, view, link->place().public_host, link->place().owner_id, who, shared::now_ms() / 1000);
		};
	}
	federation_join::JoinCheck check_join;
	if (access_options.join_view && env.get("CONCORDIA_CERNERE_JOIN_STEP_UP") == "cc:join:approve") {
		check_join = [link = sso_link.get(), permitted = access_options.join_view,
					  view = *env.get("CONCORDIA_CERNERE_JOIN_VIEW")](const std::string& cookie, const std::string& id, const std::string& ref) {
			auto result = link->check_join(cookie, id, ref);
			const auto who = link->verify(cookie);
			if (!permitted(who)) throw web_sso::CernereRejected("Owner access expired");
			const auto end = lapilli::json::parse_strict(view, {{2048, 32, 3}}).at("expiresAt").get<std::int64_t>();
			result.until_ms = std::min({result.until_ms, end * 1000, static_cast<std::int64_t>(who.expires_at) * 1000});
			return result;
		};
	}
	const http::Access access(std::move(access_options));
	//手元の口が答える名前 (http/local_names)
	http::NameGateOptions name_options;
	try {
		name_options.names = http::LocalNames::read(env);
	} catch (const std::invalid_argument& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	if (sso_config) name_options.public_hosts.push_back(sso_config->public_host);
	if (const auto name = env.get("CONCORDIA_INSTRUCTIONS_PUBLIC_HOST")) name_options.public_hosts.push_back(lapilli::text::ascii_lower(lapilli::text::js_trim(*name)));

	int port = 0;
	try {
		port = lapilli::http::resolve_port(env.get("CONCORDIA_PORT"), 11111, "CONCORDIA_PORT");
	} catch (const std::invalid_argument& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}

	//管制カードの DB (TS 版と同じ SQLite のファイル)。無ければ Hub のカードは DB に残さない
	//  本番の Concordia と入れ替えるまで (P10)、本番の DB を指さない
	std::unique_ptr<control_cards::ControlCardRepository> card_repo;
	std::unique_ptr<staff::StaffRepository> staff_repo;
	std::unique_ptr<nexus::AnswerRepository> answer_repo;
	std::unique_ptr<nexus::UsageStore> nexus_usage;	//走行ごとの使用量 (計画の §9)
	std::unique_ptr<projects::ProjectCodesRepository> project_codes;
	std::unique_ptr<org::Store> org_store;	//組織モードのときだけ
	std::unique_ptr<org::Store> dictionary_store;	//ルールとスキルの辞書。同じく組織モードのときだけ
	std::unique_ptr<org::Store> sharing_store;	//差し込みの文・ユースケース・各自へ配る物の版 (計画の決定 71)
	//後で開く接続 (Discord の台帳) のために、同じ開き方を覚えておく
	std::optional<std::string> kept_db_path;
	lapilli::sqlite::OpenOptions kept_db_options;
	if (const auto db_path = env.get("CONCORDIA_DB_PATH")) {
		try {
			lapilli::sqlite::OpenOptions db_options;
			//打ち間違いで空の DB を作らない。作ってよいときだけ CONCORDIA_DB_CREATE=1
			db_options.create = env.get("CONCORDIA_DB_CREATE") == std::optional<std::string>("1");
			db_options.wal = true;
			auto db = lapilli::sqlite::Database::open(*db_path, db_options);
			control_cards::ensure_schema(db);
			card_repo = std::make_unique<control_cards::ControlCardRepository>(std::move(db));
			//社員名簿は別の接続で同じファイルを使う (TS 版と同じ staff_members)
			auto staff_db = lapilli::sqlite::Database::open(*db_path, db_options);
			staff::ensure_staff_schema(staff_db);
			staff_repo = std::make_unique<staff::StaffRepository>(std::move(staff_db));
			//Nexus のカードへの持ち主の回答 (計画の決定 27)。C++ 版で足した表
			auto answer_db = lapilli::sqlite::Database::open(*db_path, db_options);
			nexus::ensure_answer_schema(answer_db);
			answer_repo = std::make_unique<nexus::AnswerRepository>(std::move(answer_db));
			nexus_usage = std::make_unique<nexus::UsageStore>(lapilli::sqlite::Database::open(*db_path, db_options));
			//project code の登録簿 (計画の決定 37、P7a)。TS 版と同じ project_codes・project_code_renames を読むだけ
			auto project_db = lapilli::sqlite::Database::open(*db_path, db_options);
			projects::ensure_project_codes_schema(project_db);
			project_codes = std::make_unique<projects::ProjectCodesRepository>(std::move(project_db));
			//組織の登録簿 (計画の決定 59、P9)。ソロでは表も作らない
			if (mode.mode == config::Mode::org) {
				auto org_db = lapilli::sqlite::Database::open(*db_path, db_options);
				org::ensure_schema(org_db);
				org_store = std::make_unique<org::Store>(std::move(org_db));
				//組織の辞書 (計画の決定 69)
				auto dictionary_db = lapilli::sqlite::Database::open(*db_path, db_options);
				dictionary::ensure_rules_schema(dictionary_db);
				dictionary::ensure_skills_schema(dictionary_db);
				dictionary_store = std::make_unique<org::Store>(std::move(dictionary_db), dictionary::integer_columns());
				sharing_store = app::open_sharing_store(lapilli::sqlite::Database::open(*db_path, db_options));
			}
			kept_db_path = *db_path;
			kept_db_options = db_options;
		} catch (const std::exception& error) {
			std::cerr << "concordia: database: " << error.what() << "\n";
			return 2;
		}
	} else {
		std::cerr << "concordia: CONCORDIA_DB_PATH is not set; hub cards are kept in memory only\n";
	}
	//設定の表 (計画の決定 52、P8): schema_meta・discord_config・slack_config・revisor_config・github_config。値は TS 版と同じ鍵で暗号化する。
	//  読む口は DB があれば答え、書く口は CONCORDIA_ADMIN_SETTINGS=1 のときだけ (TS 版と同じ表に書くので、入れ替え (P10) までは既定で止める)
	std::unique_ptr<settings::ConfigTables> config_tables;
	bool admin_settings_writable = false;
	try {
		admin_settings_writable = config::read_switch(env, "CONCORDIA_ADMIN_SETTINGS");
		if (kept_db_path) {
			const auto env_key = env.get("CONCORDIA_SECRET_KEY");
			auto key = shared::resolve_secret_key(env_key ? std::optional<std::string_view>(*env_key) : std::nullopt,
				(std::filesystem::current_path() / "concordia.secret.key").string());
			if (admin_settings_writable && !key) throw std::runtime_error("CONCORDIA_ADMIN_SETTINGS=1 needs CONCORDIA_SECRET_KEY or concordia.secret.key");
			std::optional<shared::SecretBox> box;
			if (key) box.emplace(std::move(*key));
			config_tables = std::make_unique<settings::ConfigTables>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options), std::move(box));
		} else if (admin_settings_writable) {
			throw std::runtime_error("CONCORDIA_ADMIN_SETTINGS=1 needs CONCORDIA_DB_PATH");
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: settings: " << error.what() << "\n";
		return 2;
	}
	//試験の占有 (service_test_claims) と確認の台帳 (confirm_runs)。TS 版と同じ DDL で、DB があれば作るか確かめる (P7f、決定 42)。
	//  書く側 (宣言・確認・develop へのマージの受け付け・カード) は TestWorkflow の旗 CONCORDIA_WORKFLOW_TEST_ENABLED=1 のときだけ。
	//  TS 版と同じ表に書くので、入れ替え (P10) までは既定で止める。読む口 (GET /v1/testing・/v1/confirm・錠) は旗によらず答える
	bool test_workflow = false;
	{
		const auto flag = env.get("CONCORDIA_WORKFLOW_TEST_ENABLED");
		if (flag && *flag != "1" && *flag != "0") {
			std::cerr << "concordia: CONCORDIA_WORKFLOW_TEST_ENABLED must be 1 or 0\n";
			return 2;
		}
		test_workflow = flag == std::optional<std::string>("1");
		if (test_workflow && !kept_db_path) {
			std::cerr << "concordia: CONCORDIA_WORKFLOW_TEST_ENABLED=1 needs CONCORDIA_DB_PATH\n";
			return 2;
		}
	}
	//確認を始めた人と OK を出す人を分けるか。既定は分けない (個人で使う形)
	const auto separate_flag = env.get("CONCORDIA_CONFIRM_SEPARATE_APPROVER");
	if (separate_flag && *separate_flag != "1" && *separate_flag != "0") {
		std::cerr << "concordia: CONCORDIA_CONFIRM_SEPARATE_APPROVER must be 1 or 0\n";
		return 2;
	}
	std::unique_ptr<checkouts::ClaimsRepository> claims_repo;
	std::unique_ptr<release::ConfirmRunsRepository> confirm_repo;
	if (kept_db_path) {
		try {
			auto claims_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
			checkouts::ensure_claims_schema(claims_db);
			claims_repo = std::make_unique<checkouts::ClaimsRepository>(std::move(claims_db));
			auto confirm_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
			release::ensure_confirm_schema(confirm_db);
			confirm_repo = std::make_unique<release::ConfirmRunsRepository>(std::move(confirm_db), shared::now_ms, nullptr);
		} catch (const std::exception& error) {
			std::cerr << "concordia: database (testing claims / confirm runs): " << error.what() << "\n";
			return 2;
		}
	}
	//Gen5 の状態 (読むだけ)。管制カードとは別の、読むだけの接続で同じファイルを読む
	std::unique_ptr<gen5::SqliteGen5Store> gen5_store;
	if (const auto db_path = env.get("CONCORDIA_DB_PATH")) {
		try {
			lapilli::sqlite::OpenOptions read_options;
			read_options.read_only = true;
			gen5_store = std::make_unique<gen5::SqliteGen5Store>(lapilli::sqlite::Database::open(*db_path, read_options));
		} catch (const std::exception& error) {
			std::cerr << "concordia: database (gen5 reader): " << error.what() << "\n";
			return 2;
		}
	}
	const auto excubitor_base = excubitor::excubitor_base_url([&env](const char* name) { return env.get(name); });
	const gen5::ExcubitorServices gen5_services(excubitor_base);
	//Actio の口 (計画の決定 38・39)。Gen5 (状態の源・採用のジョブ)・タスクの一覧 (GET /v1/taskflow/overview)・棚卸しが使う。
	//  TS 版と同じく設定が無くてもローカルの Actio を登録から見つける。読み書きは要求のときだけ (起動では繋がない)。
	//  紐付けの設定 (CONCORDIA_ACTIO_TASK_BINDINGS / EXCUBITOR_SERVICE_CONFIG_JSON) が壊れていれば起動しない
	const auto raw_env = [](const char* name) -> std::optional<std::string> {
		if (const char* value = std::getenv(name)) return std::string(value);
		return std::nullopt;
	};
	const excubitor::ExcubitorClient actio_excubitor(excubitor_base);
	std::unique_ptr<actio::Runtime> actio_runtime;
	std::unique_ptr<gen5::ActioGen5Tasks> gen5_actio;
	{
		try {
			actio::RuntimeOptions actio_options;
			actio_options.env = raw_env;
			actio_options.excubitor = &actio_excubitor;
			auto* codes_repo = project_codes.get();
			actio_options.repositories = [codes_repo] {
				std::vector<actio::RepositoryProject> out;
				if (!codes_repo) return out;
				for (const auto& row : codes_repo->list()) out.push_back(actio::RepositoryProject{row.code, row.project, row.repo_path});
				return out;
			};
			actio_options.log = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
			actio_options.warn = [](const std::string& message) { std::cerr << "concordia: actio: " << message << "\n"; };
			actio_runtime = std::make_unique<actio::Runtime>(std::move(actio_options));
		} catch (const std::exception& error) {
			std::cerr << "concordia: actio: " << error.what() << "\n";
			return 2;
		}
		if (gen5_store) gen5_actio = std::make_unique<gen5::ActioGen5Tasks>(actio_runtime->request(), actio_runtime->binding_reader());
	}
	std::unique_ptr<gen5::StatusService> gen5_status;
	if (gen5_store) {
		gen5::StatusDeps gen5_deps;
		gen5_deps.projects = gen5_store.get();
		gen5_deps.signals = gen5_store.get();
		gen5_deps.services = &gen5_services;
		gen5_deps.actio = gen5_actio.get();
		gen5_deps.now = shared::now_ms;
		gen5_deps.warn = [](const char* source, gen5::SourceErrorCode code) {
			std::cerr << "concordia: gen5 source " << source << " failed (" << gen5::source_error_code_name(code) << ")\n";
		};
		gen5_status = std::make_unique<gen5::StatusService>(std::move(gen5_deps));
	}

	const auto log = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };

	//PR の一覧 (計画の決定 40、P7d)。TS 版と同じ pr_records・revisor_config を読み、gh で埋める。
	//  全体の取り込み (gh search prs) と状態の同期 (gh pr list) は CONCORDIA_PR_FULL_SYNC_ENABLED=1・CONCORDIA_PR_RECONCILE_ENABLED=1
	//  のときだけ回す (TS 版と同じ表を両方が書くので、入れ替え (P10) までは本番で点けない)。設定が壊れていれば起動しない
	const auto pr_env = [&env](const char* name) { return env.get(name); };
	pr::FullSyncConfig pr_full_sync_config;
	pr::ReconcileConfig pr_reconcile_config;
	try {
		pr_full_sync_config = pr::read_full_sync_config(pr_env);
		pr_reconcile_config = pr::read_reconcile_config(pr_env);
	} catch (const pr::PrSyncConfigError& error) {
		std::cerr << "concordia: pr: " << error.what() << "\n";
		return 2;
	}
	std::unique_ptr<pr::PrRecordsRepository> pr_records;
	std::unique_ptr<pr::RevisorConfigRepository> revisor_config;
	if (kept_db_path) {
		try {
			auto pr_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
			pr::ensure_pr_schema(pr_db);
			pr_records = std::make_unique<pr::PrRecordsRepository>(std::move(pr_db));
			revisor_config = std::make_unique<pr::RevisorConfigRepository>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options));
		} catch (const std::exception& error) {
			std::cerr << "concordia: database (pr_records): " << error.what() << "\n";
			return 2;
		}
	} else if (pr_full_sync_config.enabled || pr_reconcile_config.enabled) {
		std::cerr << "concordia: CONCORDIA_PR_FULL_SYNC_ENABLED / CONCORDIA_PR_RECONCILE_ENABLED need CONCORDIA_DB_PATH (pr_records)\n";
		return 2;
	}
	//workflow token の状態 (GET /v1/admin/revisor/config) を読む鍵。C++ 版は鍵を作らない (無ければ暗号化した値は 503 で答える)
	std::unique_ptr<shared::SecretBox> pr_secret_box;
	try {
		const auto env_key = env.get("CONCORDIA_SECRET_KEY");
		if (auto key = shared::resolve_secret_key(env_key ? std::optional<std::string_view>(*env_key) : std::nullopt,
				(std::filesystem::current_path() / "concordia.secret.key").string())) {
			pr_secret_box = std::make_unique<shared::SecretBox>(std::move(*key));
		}
	} catch (const shared::SecretBoxError& error) {
		std::cerr << "concordia: pr: " << error.what() << "\n";
		return 2;
	}
	//Revisor の local PR の読み取り。TS 版と同じく Excubitor の "revisor" から port を引き、要求のときだけ読む
	pr::RevisorReaderOptions revisor_options;
	revisor_options.find = [&actio_excubitor] { return actio_excubitor.find_service("revisor", pr::kRevisorLookupTimeoutMs); };
	const pr::RevisorReader revisor_reader(std::move(revisor_options));
	http::PrRouteDeps pr_route_deps;
	pr_route_deps.repo = pr_records.get();
	pr_route_deps.revisor = revisor_reader.reader();
	pr_route_deps.revisor_config = revisor_config.get();
	pr_route_deps.secret_box = pr_secret_box.get();
	pr_route_deps.warn = log;
	//Discord の /prs・/rv-prs と Slack の /concordia prs は同じ口を手元で呼ぶ
	const pr::LocalGet pr_local_get = [&pr_route_deps](const std::string& path, const std::string& query) {
		lapilli::http::ServerRequest request;
		request.method = "GET";
		request.path = path;
		request.query = query;
		request.target = query.empty() ? path : path + "?" + query;
		request.remote_address = "127.0.0.1";
		const auto response = http::handle_prs(pr_route_deps, request, http::RequestContext{});
		if (!response) return pr::LocalResponse{404, R"({"error":"not_found"})"};
		return pr::LocalResponse{response->status, response->body};
	};
	//キューのチャンネルの投稿 (下で Discord を見てから作る)。取り込み・同期で行が変われば書き直す
	std::unique_ptr<shared::Periodic> pr_queue_channel;
	const std::function<void()> pr_changed = [&pr_queue_channel] {
		if (pr_queue_channel) pr_queue_channel->trigger();
	};
	//確認の Actio のタスク (TS 版 ActioTaskStore の create / updateStatus のうち確認が使う分) と、develop へのマージの受け付け (P7f)
	auto release_actio = std::make_shared<actio::WorkflowClient>(actio_runtime->request(),
		[](const std::string& message) { std::cerr << "concordia: actio: " << message << "\n"; });
	const auto release_bindings = actio_runtime->binding_reader();
	auto service_map = std::make_shared<release::ServiceMap>([&actio_excubitor] { return actio_excubitor.list_services(); }, shared::now_ms,
		[](const std::string& message) { std::cerr << "concordia: " << message << "\n"; });
	std::function<void()> release_changed;	//カードを写し直す (下で見回りを作ってから入れる)
	std::function<void(const pr::DevelopMerge&)> on_develop_merge;
	if (test_workflow && confirm_repo) {
		release::IntakeDeps intake;
		intake.repo = confirm_repo.get();
		intake.resolve_service_code = [service_map](const std::string& repo_name) { return service_map->resolve(repo_name); };
		intake.create_task = [release_actio, release_bindings](const release::ConfirmTaskInput& task) {
			const auto binding = release::select_confirm_binding(release_bindings(actio::BindingScope::project(lapilli::text::ascii_lower(task.repo_name))),
				task.repo_name);
			actio::CreateInput input;
			input.source_ref = task.source_ref;
			input.title = task.title;
			input.body = task.body;
			input.kind = task.kind;
			const auto created = release_actio->create(binding, input);
			return "actio:" + created.task.at("id").get<std::string>();
		};
		on_develop_merge = [intake, &release_changed](const pr::DevelopMerge& merge) {
			const auto result = release::intake_develop_merge(intake, release::DevelopMergeEvent{merge.repo_origin, merge.number, merge.title, merge.url});
			if (result.created) {
				std::cerr << "concordia: release/confirm-intake: develop merge -> 確認待ちに積んだ repo=" << merge.repo_origin << " pr=" << merge.number << "\n";
				if (release_changed) release_changed();
			}
		};
	}
	std::unique_ptr<shared::Periodic> pr_full_sync;
	std::unique_ptr<shared::Periodic> pr_reconcile;
	if (pr_records && (pr_full_sync_config.enabled || pr_reconcile_config.enabled)) {
		const auto run = pr::gh_cli_runner();
		auto* repo = pr_records.get();
		const auto pr_warn = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		if (pr_full_sync_config.enabled && !pr_full_sync_config.owner.empty()) {
			const auto config = pr_full_sync_config;
			pr_full_sync = std::make_unique<shared::Periodic>("pr full-sync",
				std::chrono::milliseconds(static_cast<std::int64_t>(config.minutes * 60000)), pr::kFullSyncInitialDelay,
				[repo, run, config, pr_warn, pr_changed] {
					const auto result = pr::run_full_sync(*repo, run, config, pr_warn, pr_changed);
					if (result.inserted > 0) {
						pr_warn("pr full-sync: found=" + std::to_string(result.found) + " inserted=" + std::to_string(result.inserted));
					}
				},
				pr_warn);
			std::cerr << "concordia: pr full-sync on (owner " << config.owner << ", every " << lapilli::json::number_to_js_string(config.minutes)
					  << " min)\n";
		}
		if (pr_reconcile_config.enabled) {
			const auto config = pr_reconcile_config;
			const auto fetch = pr::gh_fetch_prs(run);
			pr_reconcile = std::make_unique<shared::Periodic>("pr reconcile",
				std::chrono::milliseconds(static_cast<std::int64_t>(config.minutes * 60000)), pr::kReconcileInitialDelay,
				[repo, fetch, config, pr_warn, pr_changed, on_develop_merge] {
					const auto result = pr::run_reconcile(*repo, fetch, config, pr_warn, pr_changed, on_develop_merge);
					if (result.updated > 0) {
						pr_warn("pr reconcile: scanned=" + std::to_string(result.scanned) + " updated=" + std::to_string(result.updated));
					}
				},
				pr_warn);
			std::cerr << "concordia: pr reconcile on (every " << lapilli::json::number_to_js_string(config.minutes) << " min)\n";
		}
	}

	//連合の口とタスクの台帳 (計画の決定 19・20)。CONCORDIA_FEDERATION_LISTEN=1 のときだけ立てる
	//  拠点の登録とトークンの発行は /v1/federation/sites (計画の決定 25)。同じ拠点を TS 版の口と取り合わない
	std::unique_ptr<federation::FederationRuntime> federation_runtime;
	try {
		federation_runtime = federation::create_federation_runtime([&env](const char* name) { return env.get(name); }, log,
			"concordia-native/0.1.0", (std::filesystem::current_path() / "concordia.secret.key").string());
	} catch (const federation::FederationConfigError& error) {
		std::cerr << "concordia: federation: " << error.what() << "\n";
		return 2;
	}
	//LINE の中継 (計画の決定 32)。CONCORDIA_LINE_WEBHOOK=1 のときだけ立てる
	//  TS 版と同じ DB の schema_meta と line_talk_links を使うので、同じ DB に TS 版の口と並べて立てない
	std::unique_ptr<line_webhook::Runtime> line_runtime;
	try {
		line_runtime = line_webhook::create_runtime([&env](const char* name) { return env.get(name); }, log,
			(std::filesystem::current_path() / "concordia.secret.key").string());
	} catch (const line_webhook::LineConfigError& error) {
		std::cerr << "concordia: line webhook: " << error.what() << "\n";
		return 2;
	}
	//Nexus の観測とカードの受け口 (計画の決定 26)。拠点と Cernere の利用者の対応は CONCORDIA_NEXUS_OWNERS
	std::map<std::string, std::string> nexus_owners;
	if (const auto raw = env.get("CONCORDIA_NEXUS_OWNERS")) {
		try {
			nexus_owners = nexus::parse_nexus_owners(*raw);
		} catch (const std::invalid_argument& error) {
			std::cerr << "concordia: " << error.what() << "\n";
			return 2;
		}
	}
	nexus::ObservationStore nexus_observations;
	std::unique_ptr<federation::LedgerTaskDistributor> gen5_tasks;
	if (federation_runtime) gen5_tasks = std::make_unique<federation::LedgerTaskDistributor>(federation_runtime->ledger());

	//Gen5 の送り手 (記録とジョブを積む)。CONCORDIA_GEN5_PROJECTS があるときだけ動く (計画の決定 18)
	//  連合の口があれば実装のジョブをタスク台帳へ出す (計画の決定 21)
	//  書き込みはどちらか一方から。TS 版の Concordia が同じ DB に書いている間は設定しない
	std::unique_ptr<gen5::ActioGen5TaskWriter> gen5_actio_writer;
	std::unique_ptr<gen5::DriverRuntime> gen5_driver;
	if (const auto raw = env.get(gen5::kProjectsEnv); raw && !lapilli::text::js_trim(*raw).empty()) {
		const auto db_path = env.get("CONCORDIA_DB_PATH");
		if (!db_path) {
			std::cerr << "concordia: " << gen5::kProjectsEnv << " needs CONCORDIA_DB_PATH\n";
			return 2;
		}
		//Conflux の宛先 (TS 版 gen5ConfluxTarget)。C++ 版で Conflux を呼ぶ提案のジョブ (Calliope) はまだ無いので、
		//  CONCORDIA_GEN5_MODE / CONFLUX_URL / CONFLUX_HOOK_TOKEN のどれかがあるときだけ確かめ、壊れていれば起動しない
		//  (どれも無いときは今までどおり動かす。組織モードの既定でトークンが無いのを理由に止めない)
		if (raw_env("CONCORDIA_GEN5_MODE") || raw_env("CONFLUX_URL") || raw_env("CONFLUX_HOOK_TOKEN")) {
			try {
				const auto gen5_mode = gen5::parse_gen5_mode(raw_env("CONCORDIA_GEN5_MODE"));
				const auto target = gen5::gen5_conflux_target(raw_env, gen5::read_conflux_hook(raw_env), gen5_mode);
				std::cerr << "concordia: gen5 mode " << gen5_mode << ", conflux " << target.base << (target.token ? " (hook token)" : " (personal, no token)") << "\n";
			} catch (const std::exception& error) {
				std::cerr << "concordia: gen5 conflux: " << error.what() << "\n";
				return 2;
			}
		}
		if (actio_runtime) gen5_actio_writer = std::make_unique<gen5::ActioGen5TaskWriter>(actio_runtime->request(), actio_runtime->binding_reader());
		try {
			gen5::DriverRuntimeOptions driver_options;
			driver_options.db_path = *db_path;
			driver_options.open.wal = true;
			driver_options.open.busy_timeout_ms = 5000;
			driver_options.config = gen5::parse_projects_config(*raw);
			driver_options.now = shared::now_ms;
			driver_options.warn = [](const std::string& message) { std::cerr << "concordia: gen5 driver: " << message << "\n"; };
			driver_options.tasks = gen5_tasks.get();
			driver_options.actio = gen5_actio_writer.get();
			gen5_driver = gen5::DriverRuntime::create(std::move(driver_options));
		} catch (const std::exception& error) {
			std::cerr << "concordia: " << gen5::kProjectsEnv << ": " << error.what() << "\n";
			return 2;
		}
		if (gen5_driver) {
			std::cerr << "concordia: gen5 driver enabled; do not run it while the TS Concordia writes the same database\n";
		}
	}

	//サービス間の通信 (spec/feature/service-chain.md)。CONCORDIA_SERVICE_LINK=1 のときだけ開き、確認・配備・/ex-run・/ex-reboot の
	//  起動と停止を、途中で Concordia が再起動しても続けられる仕事として Excubitor に頼む。開かなければ、今の HTTP の口のまま。
	//  CONCORDIA_SERVICE_LINK_REVISOR=1 なら、マージ・提出・審査のやり直しも同じように Revisor に頼む
	//  revisor_settled: 頼んだ仕事の終わりの行き先。待ち受けを始める前に一度だけ入れ、その後で resume する
	const auto revisor_settled = std::make_shared<pr::RevisorSettledHandler>();
	std::unique_ptr<chain::Runtime> chain_runtime;
	std::optional<worker_gate::GateConfig> gate_config;
	chain::WorkerSites tailnet_workers;
	{
		auto gate = worker_gate::read_gate_config(env);
		if (!gate) {
			std::cerr << "concordia: " << gate.error() << "\n";
			return 2;
		}
		gate_config = *gate;
		auto link_config = chain::read_link_config(env, config::take_secret_env);
		if (!link_config) {
			std::cerr << "concordia: " << link_config.error() << "\n";
			return 2;
		}
		auto worker_listen = chain::read_worker_listen(env);
		if (!worker_listen) {
			std::cerr << "concordia: " << worker_listen.error() << "\n";
			return 2;
		}
		if (*worker_listen) {
			if (!*link_config) {
				std::cerr << "concordia: CONCORDIA_WORKER_LISTEN needs CONCORDIA_SERVICE_LINK=1\n";
				return 2;
			}
			(*link_config)->remote = std::move((*worker_listen)->place);
			(*link_config)->workers = std::move((*worker_listen)->workers);
			tailnet_workers = (*link_config)->workers;
		}
		if (*link_config) {
			if (!kept_db_path) {
				std::cerr << "concordia: CONCORDIA_SERVICE_LINK=1 needs CONCORDIA_DB_PATH\n";
				return 2;
			}
			try {
				auto started = chain::Runtime::start(**link_config, lapilli::sqlite::Database::open(*kept_db_path, kept_db_options), log,
					{.revisor = [revisor_settled](const pr::RevisorSettled& settled) {
						if (*revisor_settled) (*revisor_settled)(settled);
					}});
				if (!started) {
					std::cerr << "concordia: " << started.error() << "\n";
					return 2;
				}
				chain_runtime = std::move(*started);
				if (auto link = chain_runtime->actio()) actio_runtime->transport().use_link(std::move(link));
			} catch (const std::exception& error) {
				std::cerr << "concordia: database (service chain): " << error.what() << "\n";
				return 2;
			}
			std::cerr << "concordia: service link on (excubitor" << (chain_runtime->revisor() != nullptr ? ", revisor" : "") << (chain_runtime->actio() ? ", actio" : "") << (chain_runtime->compute() != nullptr ? ", compute" : "") << (chain_runtime->calls_memoria() ? ", memoria" : "") << (chain_runtime->delegations() != nullptr ? "; takes delegations" : "") << ")\n";
		}
	}
	//Revisor の書く側・マージ後の受付・知らせ (計画の決定 41、P7e)。Cc は LLM のセッションを起こさない
	//  (セッションの提出・fast lane・審査結果の inject・Muse への指令は写さない)。
	//  マージと取り下げは管理トークンか持ち主の SSO だけ。workflow token は TS 版と同じ revisor_config から要求のたびに読む (ログに出さない)
	auto* revisor_config_ptr = revisor_config.get();
	auto* revisor_secret_box = pr_secret_box.get();
	const auto find_revisor = [&actio_excubitor](const std::string& code) { return actio_excubitor.find_service(code, pr::kRevisorLookupTimeoutMs); };
	pr::RevisorWriterOptions writer_options;
	const std::function<int()> resolve_revisor_port = [find_revisor] {
		const auto port = excubitor::resolve_service_port(find_revisor("revisor"));
		if (!port) throw std::runtime_error("Excubitor service \"revisor\" has no valid port");
		return *port;
	};
	writer_options.resolve_port = resolve_revisor_port;
	{
		//提出の口は TS 版 RevisorEndpointResolver と同じく、Excubitor が答えなければ前に解決したポートを /health で確かめて使う
		excubitor::EndpointOptions endpoint;
		endpoint.service_code = "revisor";
		endpoint.find = find_revisor;
		endpoint.answers = [](int port) {
			try {
				lapilli::http::ClientRequest request;
				request.url = "http://127.0.0.1:" + std::to_string(port) + "/health";
				request.timeout = std::chrono::milliseconds(2000);
				request.connect_timeout = std::chrono::milliseconds(2000);
				request.max_body = 64 * 1024;
				const auto response = lapilli::http::fetch(request);
				const auto body = lapilli::json::try_parse(response.body);
				return response.ok() && body && pr::is_revisor_health(*body);
			} catch (const std::exception&) {
				return false;
			}
		};
		endpoint.now = shared::now_ms;
		auto resolver = std::make_shared<excubitor::EndpointResolver>(std::move(endpoint));
		writer_options.resolve_submission_port = [resolver] {
			try {
				return resolver->resolve_port();
			} catch (const excubitor::EndpointUnresolved& error) {
				throw pr::RevisorRequestError(pr::revisor_unresolved_message_from(error.what()), "lookup_failed");
			}
		};
	}
	const std::function<std::string()> revisor_token = [revisor_config_ptr, revisor_secret_box]() -> std::string {
		if (!revisor_config_ptr) return {};
		try {
			return pr::resolve_revisor_workflow_token(revisor_config_ptr->get(pr::kRevisorWorkflowTokenKey), revisor_secret_box).token;
		} catch (const std::exception&) {
			return {};
		}
	};
	writer_options.token = revisor_token;
	writer_options.now = shared::now_ms;
	writer_options.work = chain_runtime ? chain_runtime->revisor() : nullptr;
	const pr::RevisorWriter revisor_writer(std::move(writer_options));
	gen5::Driver* gen5_events = gen5_driver ? &gen5_driver->driver() : nullptr;
	//local PR が変わった合図 (TS 版の pr.changed の代わり)。審査の掲示 (P7i) が有効なら後で中身を入れる。
	//  Revisor の知らせ・マージ・取り下げのたびに呼ぶ。中身は待ち受けを始める前に一度だけ入れる
	const auto local_pr_changed = std::make_shared<std::function<void()>>();
	const auto revisor_notice = [gen5_events, local_pr_changed](const std::string& text, std::int64_t ts) {
		if (gen5_events) gen5_events->on_revisor_notice(std::string("revisor"), text, ts);
		if (*local_pr_changed) (*local_pr_changed)();
	};
	//同じ DB の表を読むための接続は要求のたびに開く (表が無い構成もある)
	const std::function<std::optional<lapilli::sqlite::Database>()> open_db = [&kept_db_path, &kept_db_options]() -> std::optional<lapilli::sqlite::Database> {
		if (!kept_db_path) return std::nullopt;
		return lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
	};
	//作業の根は設定 (schema_meta) が先で、無ければ env
	const std::function<std::vector<std::string>()> workspace_roots = [tables = config_tables.get(), &env] {
		if (!tables) return pr::configured_workspace_roots([&env](const char* name) { return env.get(name); });
		const auto stored = tables->snapshot();
		return admin::AdminSettings(stored, env).workspace_roots();
	};
	//Conflux のマージの観測とフック (CONCORDIA_CONFLUX_INTEGRATIONS・CONCORDIA_MERGE_PLAYTEST_RETURN・CONFLUX_URL + CONFLUX_HOOK_TOKEN)。
	//  どれかがあるときだけ動かす。TS 版と同じ表 (merge_playtest_returns など) に書くので、入れ替え (P10) までは本番で設定しない
	conflux::ConfluxConfig conflux_config;
	try {
		conflux_config = conflux::read_conflux_config(raw_env);
	} catch (const conflux::ConfluxConfigError& error) {
		std::cerr << "concordia: conflux: " << error.what() << "\n";
		return 2;
	}
	std::unique_ptr<conflux::MergeReturnStore> merge_return_store;
	std::unique_ptr<conflux::MergeObserver> merge_observer;
	std::unique_ptr<conflux::ConfluxWorker> conflux_worker;
	std::unique_ptr<shared::Periodic> conflux_tick;
	if (conflux_config.any()) {
		if (!kept_db_path) {
			std::cerr << "concordia: conflux settings need CONCORDIA_DB_PATH\n";
			return 2;
		}
		try {
			auto db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
			conflux::ensure_conflux_schema(db);
			merge_return_store = std::make_unique<conflux::MergeReturnStore>(std::move(db));
		} catch (const std::exception& error) {
			std::cerr << "concordia: database (conflux): " << error.what() << "\n";
			return 2;
		}
		auto* codes_repo = project_codes.get();
		if (!conflux_config.merge_returns.empty()) {
			if (!gen5_events) std::cerr << "concordia: conflux: merge returns are recorded, but nothing replays them without CONCORDIA_GEN5_PROJECTS\n";
			std::vector<std::string> enabled_codes;
			for (const auto& [code, settings] : conflux_config.merge_returns) enabled_codes.push_back(code);
			conflux::MergeObserverDeps observer;
			observer.enabled_at = merge_return_store->sync_enabled_projects(enabled_codes, shared::now_ms());
			observer.store = merge_return_store.get();
			const auto returns = conflux_config.merge_returns;
			observer.settings = [returns](const std::string& code) -> std::optional<conflux::MergeReturnSettings> {
				const auto it = returns.find(code);
				if (it == returns.end()) return std::nullopt;
				return it->second;
			};
			observer.list_projects = [codes_repo] {
				std::vector<conflux::ObserverProject> out;
				if (codes_repo) for (const auto& row : codes_repo->list()) out.push_back({row.code, row.repo_origin});
				return out;
			};
			observer.find_project_by_repo_origin = [codes_repo](const std::string& origin) -> std::optional<conflux::ObserverProject> {
				const auto row = codes_repo ? codes_repo->find_by_repo_origin(origin) : std::nullopt;
				if (!row) return std::nullopt;
				return conflux::ObserverProject{row->code, row->repo_origin};
			};
			observer.pull_request = [&revisor_writer](const std::string& id) { return revisor_writer.get_local_pr_detail(id); };
			observer.list_merges = [&revisor_writer](std::int64_t since) { return revisor_writer.list_merged_local_pr_facts_since(since); };
			observer.report = log;
			observer.now = shared::now_ms;
			observer.on_recorded = [gen5_events](const conflux::MergeReturnRecord& record) {
				if (gen5_events) {
					gen5_events->on_merge_return({record.observation_key, record.project_code, record.merge_commit_sha, record.branch, record.status});
				}
			};
			merge_observer = std::make_unique<conflux::MergeObserver>(std::move(observer));
		}
		conflux::ConfluxWorkerDeps worker;
		worker.store = merge_return_store.get();
		worker.integrations = conflux_config.integrations;
		worker.pull_request = [&revisor_writer](const std::string& id) { return revisor_writer.get_local_pr_detail(id); };
		worker.observer = merge_observer.get();
		worker.hook = conflux_config.hook;
		worker.warn = log;
		worker.now = shared::now_ms;
		conflux_worker = std::make_unique<conflux::ConfluxWorker>(std::move(worker));
		auto* worker_ptr = conflux_worker.get();
		conflux_tick = std::make_unique<shared::Periodic>("conflux worker", std::chrono::milliseconds(2000), [worker_ptr] { worker_ptr->tick(); }, log, true);
		std::cerr << "concordia: conflux on (integrations " << conflux_config.integrations.size() << ", merge returns "
				  << conflux_config.merge_returns.size() << (conflux_config.hook ? ", hook" : "") << ")\n";
	}
	auto* conflux_ptr = conflux_worker.get();
	const std::function<void()> merged_notice = [conflux_ptr, local_pr_changed] {
		if (conflux_ptr) conflux_ptr->poll_now();
		if (*local_pr_changed) (*local_pr_changed)();
	};
	//Revisor の知らせの巡回の代わり (Revisor が POST /v1/revisor/notices を送れるようになるまで)。CONCORDIA_REVISOR_POLL_FALLBACK=1 のときだけ
	std::unique_ptr<pr::RevisorNoticeWatcher> notice_watcher;
	std::unique_ptr<shared::Periodic> notice_poll;
	{
		const auto flag = env.get("CONCORDIA_REVISOR_POLL_FALLBACK");
		if (flag && *flag != "1" && *flag != "0") {
			std::cerr << "concordia: CONCORDIA_REVISOR_POLL_FALLBACK must be 1 or 0\n";
			return 2;
		}
		if (flag == std::optional<std::string>("1")) {
			if (!gen5_events) {
				std::cerr << "concordia: CONCORDIA_REVISOR_POLL_FALLBACK=1 needs CONCORDIA_GEN5_PROJECTS (the notices go to the gen5 driver)\n";
				return 2;
			}
			notice_watcher = std::make_unique<pr::RevisorNoticeWatcher>(pr::NoticeWatcherDeps{
				[&revisor_writer] { return revisor_writer.list_local_pr_summaries(); },
				[revisor_notice, merged_notice](const std::string& text, std::int64_t ts) {
					revisor_notice(text, ts);
					if (http::is_merged_notice(text)) merged_notice();
				},
				shared::now_ms});
			auto* watcher = notice_watcher.get();
			notice_poll = std::make_unique<shared::Periodic>("revisor notice fallback", std::chrono::milliseconds(60000), [watcher] { watcher->poll(); },
				log, true);
			std::cerr << "concordia: revisor notice polling fallback on (every 60 s)\n";
		}
	}
	//登録簿の書き込みと登録テスト (計画の決定 54)。TS 版と同じ表と Revisor の登録に書くので、入れ替え (P10) までは既定で切
	bool project_codes_write = false;
	try {
		project_codes_write = config::read_switch(env, "CONCORDIA_PROJECT_CODES_WRITE");
		if (project_codes_write && !project_codes) throw std::runtime_error("CONCORDIA_PROJECT_CODES_WRITE=1 needs CONCORDIA_DB_PATH");
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//組織の登録簿の書き込み (計画の決定 59)。同じ理由で既定で切
	bool org_write = false;
	try {
		org_write = config::read_switch(env, "CONCORDIA_ORG_WRITE");
		if (org_write && !org_store) throw std::runtime_error("CONCORDIA_ORG_WRITE=1 needs CONCORDIA_MODE=org and CONCORDIA_DB_PATH");
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	pr::RepositoryClientOptions repository_options;
	repository_options.resolve_port = resolve_revisor_port;
	repository_options.token = revisor_token;
	repository_options.now = shared::now_ms;
	const auto repository_admin = pr::repository_client(std::move(repository_options));
	http::SlowLane repository_lane(1, 4);
	pr::RepositorySnapshot repository_snapshot({repository_admin.list, [&repository_lane](std::function<void()> job) { return repository_lane.post(std::move(job)); },
		shared::now_ms});
	http::RevisorWriteRouteDeps revisor_write_deps;
	revisor_write_deps.mode = mode;
	revisor_write_deps.now_ms = shared::now_ms;
	revisor_write_deps.log = log;
	revisor_write_deps.on_notice = revisor_notice;
	revisor_write_deps.on_merged_notice = merged_notice;
	if (project_codes) {
		auto* codes_repo = project_codes.get();
		pr::LocalPrActionDeps actions;
		actions.get_local_pr = [&revisor_writer](const std::string& id) { return revisor_writer.get_local_pr(id); };
		actions.merge = [&revisor_writer, merged_notice](const std::string& id) {
			revisor_writer.merge_local_pr(id);
			merged_notice();
		};
		actions.close = [&revisor_writer, local_pr_changed](const std::string& id, const std::optional<std::string>& reason) {
			revisor_writer.close_local_pr(id, reason);
			if (*local_pr_changed) (*local_pr_changed)();
		};
		actions.is_registered_project = [codes_repo](const std::string& origin) { return codes_repo->find_by_repo_origin(origin).has_value(); };
		//team_repos は読むだけ (表が無ければ割り当て無し)
		actions.is_team_repo = [open_db](const std::string& origin) {
			auto db = open_db();
			if (!db || db->table_columns("team_repos").empty()) return false;
			const auto target = lapilli::text::ascii_lower(shared::normalize_repo_origin(origin));
			if (target.empty()) return false;
			bool found = false;
			db->prepare("SELECT repo_origin FROM team_repos").for_each([&](const lapilli::sqlite::Statement& s) {
				if (!s.column_is_null(0) && lapilli::text::ascii_lower(shared::normalize_repo_origin(s.column_text(0))) == target) found = true;
			});
			return found;
		};
		actions.log = [](const std::string& level, const std::string& message, const lapilli::Json& fields) {
			std::cerr << "concordia: [" << level << "] " << message << " " << fields.dump() << "\n";
		};
		revisor_write_deps.actions = std::move(actions);
		//直指定の提出 (repo_path は workspace roots の中だけ。受け入れの証拠を求めるプロジェクトは確かめる)
		pr::LocalPrSubmissionDeps submission;
		submission.revisor = revisor_writer.gateway();
		const auto git = pr::git_cli_runner();
		submission.list_branch_commits = [git](const std::string& path, const std::string& base, const std::string& branch) {
			return pr::list_branch_commits(git, path, base, branch);
		};
		submission.on_review_submitted = [gen5_events](const pr::LocalPrSummary& pull_request, const std::string&) {
			if (gen5_events) {
				gen5_events->on_review_submitted({pull_request.id, static_cast<long long>(pull_request.number), pull_request.repository,
					pull_request.head_ref, pull_request.head_sha});
			}
		};
		submission.log.info = [](const std::string& message, const lapilli::Json& fields) { std::cerr << "concordia: " << message << " " << fields.dump() << "\n"; };
		submission.log.warn = submission.log.info;
		revisor_write_deps.submit_direct = [submission, git, workspace_roots, codes_repo](const pr::DirectLocalPrRequest& request) {
			pr::DirectLocalPrDeps direct;
			direct.submission = submission;
			direct.workspace_roots = workspace_roots;
			direct.git = git;
			const auto branch = request.branch;
			direct.acceptance_gap = [git, codes_repo, branch](const std::string& repo_path, const std::optional<std::string>& origin) -> std::optional<std::string> {
				auto project = origin ? codes_repo->find_by_repo_origin(*origin) : std::nullopt;
				if (!project) project = codes_repo->find_by_repo_path(repo_path);
				if (!project || !(project->ddd_enabled || project->tests_required || project->ontime_tests_required)) return std::nullopt;
				return pr::code_acceptance_gap(git, repo_path, branch);
			};
			return pr::submit_direct_local_pr(direct, request);
		};
	}
	//チェックアウトの錠 (C5)。試験の占有 (service_test_claims、P7f から C++ 版も書く) を読む。DB が無い・表が読めなければ 503
	revisor_write_deps.lock.claims = [claims = claims_repo.get()](std::int64_t now_sec) -> std::optional<std::vector<checkouts::TestClaim>> {
		if (!claims) return std::nullopt;
		return claims->list_active(now_sec);
	};
	revisor_write_deps.lock.workspace_roots = workspace_roots;
	revisor_write_deps.lock.log = [](const std::string& level, const std::string& message) { std::cerr << "concordia: [" << level << "] " << message << "\n"; };
	{
		checkouts::ServiceVersionsDeps versions;
		auto* codes_repo = project_codes.get();
		const auto row_of = [](const projects::ProjectCodeRow& row) { return checkouts::ProjectLookupRow{row.code, row.project, row.repo_path, row.repo_origin}; };
		versions.projects.list = [codes_repo, row_of] {
			std::vector<checkouts::ProjectLookupRow> out;
			if (codes_repo) for (const auto& row : codes_repo->list()) out.push_back(row_of(row));
			return out;
		};
		versions.projects.find_by_code = [codes_repo, row_of](const std::string& code) -> std::optional<checkouts::ProjectLookupRow> {
			const auto row = codes_repo ? codes_repo->find_by_code(code) : std::nullopt;
			if (!row) return std::nullopt;
			return row_of(*row);
		};
		versions.projects.find_by_repo_origin = [codes_repo, row_of](const std::string& origin) -> std::optional<checkouts::ProjectLookupRow> {
			const auto row = codes_repo ? codes_repo->find_by_repo_origin(origin) : std::nullopt;
			if (!row) return std::nullopt;
			return row_of(*row);
		};
		versions.versions = [&revisor_reader](const std::vector<std::string>& services) {
			return checkouts::fetch_service_versions({}, revisor_reader.base_url(), services);
		};
		versions.inspect_repo = http::inspect_implementation_repo;
		versions.warn = log;
		revisor_write_deps.versions = std::move(versions);
	}

	hub::NullCardSink null_cards;
	std::unique_ptr<hub::DbCardSink> db_cards;
	if (card_repo) db_cards = std::make_unique<hub::DbCardSink>(*card_repo, shared::now_ms, shared::random_uuid, log);
	hub::CardSink& cards = db_cards ? static_cast<hub::CardSink&>(*db_cards) : static_cast<hub::CardSink&>(null_cards);
	hub::HubBoard board(hub_config, cards);
	if (card_repo) {
		try {
			const auto restored = hub::restore_hub_cards(board, *card_repo, shared::now_ms());
			std::cerr << "concordia: hub cards restored " << restored.restored << ", closed " << restored.closed << " (service removed)\n";
		} catch (const std::exception& error) {
			std::cerr << "concordia: hub cards: " << error.what() << "\n";
			return 2;
		}
	}
	hub::HttpStatusFetcher fetcher;
	hub::HubReader reader(hub_config, fetcher, board, shared::now_ms);
	std::set<std::string> codes;
	std::map<std::string, std::string> notify_tokens;
	for (const auto& service : hub_config.services) {
		codes.insert(service.code);
		if (service.token) notify_tokens[service.code] = *service.token;
	}
	hub::NotifyThrottle throttle(codes);

	http::RouteDeps deps;
	deps.mode = mode;
	deps.board = &board;
	deps.throttle = &throttle;
	deps.refresh = [&reader](const std::string& code) { reader.request_refresh(code); };
	deps.clock = shared::now_ms;
	deps.notify_tokens = std::move(notify_tokens);
	deps.hub_services = hub_config.services.size();
	deps.service_version = app::running_version(raw_env);
	deps.cards = card_repo.get();
	deps.staff.repo = staff_repo.get();
	deps.project_codes.repo = project_codes.get();
	deps.project_codes.org = org_store.get();
	deps.project_code_write.enabled = project_codes_write;
	deps.project_code_write.repo = project_codes.get();
	deps.project_code_write.now_ms = shared::now_ms;
	deps.project_code_write.org = org_store.get();
	deps.org.org_mode = mode.mode == config::Mode::org;
	deps.org.write_enabled = org_write;
	deps.org.store = org_store.get();
	if (org_write) std::cerr << "concordia: organization registry writes on (/v1/{departments,teams,requester-profiles,subsidiaries,harness-rules,rules,skills,use-cases,dictionary,admin/inject-*}, admin token required)\n";
	deps.org.clock = {shared::now_ms, shared::random_uuid};
	deps.org.secret_box = pr_secret_box.get();
	//スキルのカタログは起動時と POST /v1/skills/refresh でだけ走査する
	dictionary::SkillCatalog skill_catalog([workspace_roots, &env] {
		const auto roots = workspace_roots();
		return dictionary::SkillRoots{roots.empty() ? std::string() : roots.front(), env.get("HOME").value_or(env.get("USERPROFILE").value_or(""))};
	}, shared::now_ms);
	deps.dictionary = {deps.org.org_mode, org_write, dictionary_store.get(), org_store.get(), &skill_catalog, deps.org.clock};
	if (dictionary_store) skill_catalog.refresh();
	deps.org.thinking_messages = [tables = config_tables.get(), &env] {
		const auto stored = tables ? tables->snapshot().get(settings::SettingStore::Meta, "admin.thinking_messages_enabled") : std::nullopt;
		const auto value = lapilli::text::js_trim(stored.value_or("")).empty() ? env.get("CONCORDIA_THINKING_MESSAGES_ENABLED").value_or("") : *stored;
		return lapilli::text::js_trim(value) == "1" || lapilli::text::js_trim(value) == "true";
	};
	deps.project_code_write.workspace_roots = workspace_roots;
	deps.project_code_write.inspect_repo = http::inspect_implementation_repo;
	deps.project_code_write.revisor = repository_admin;
	deps.project_code_write.revisor_snapshot = &repository_snapshot;
	deps.project_code_write.log = log;
	if (project_codes) deps.project_codes.revisor = &repository_snapshot;
	if (project_codes_write) {
		deps.project_codes.repair_workflow = [repo = project_codes.get()](const std::string& code, const std::optional<std::string>& workflow) {
			repo->set_revisor_workflow(code, workflow, shared::now_ms());
		};
		std::cerr << "concordia: project code registry writes on (/v1/project-codes, admin token required)\n";
	}
	deps.gen5 = gen5_status.get();
	deps.tasks = federation_runtime ? &federation_runtime->ledger() : nullptr;
	if (federation_runtime) {
		auto* runtime = federation_runtime.get();
		deps.federation_sites.sites = &runtime->sites();
		deps.federation_sites.connected_sites = [runtime] { return runtime->connected_sites(); };
		deps.federation_sites.disconnect_site = [runtime, &nexus_observations](const std::string& id) {
			runtime->disconnect_site(id);
			nexus_observations.forget(id);
		};
		deps.nexus.sites = &runtime->sites();
	}
	if (line_runtime) {
		auto* runtime = line_runtime.get();
		deps.line_webhook.settings = &runtime->settings();
		deps.line_webhook.talk_links = &runtime->talk_links();
		deps.line_webhook.targets = [runtime] { return runtime->targets(); };
		deps.line_webhook.read_targets_setting = [runtime] { return runtime->targets_setting(); };
		deps.line_webhook.write_targets_setting = [runtime](const std::vector<std::string>& entries) { runtime->write_targets_setting(entries); };
	}
	deps.nexus.observations = &nexus_observations;
	deps.nexus.cards = card_repo.get();
	deps.nexus.answers = answer_repo.get();
	deps.nexus.owners = nexus_owners;
	deps.nexus.now_ms = shared::now_ms;
	deps.nexus.new_id = shared::random_uuid;
	deps.monitor.observations = &nexus_observations;
	deps.monitor.accepts_observations = deps.nexus.sites != nullptr;
	deps.monitor.owners = nexus_owners;
	deps.monitor.now_ms = shared::now_ms;
	deps.monitor.workspace_roots = workspace_roots;
	//各自の Nexus へ配る辞書 (計画の決定 71)。旗はルールとスキルの辞書と同じ CONCORDIA_ORG_WRITE
	app::connect_sharing(deps, sharing_store.get(), "http://127.0.0.1:" + std::to_string(port));
	//使用量の集計 (計画の §9)。CONCORDIA_NEXUS_USAGE=1 のときだけ受けてためる。読む口は切でも動く
	try {
		app::connect_nexus_usage(deps, nexus_usage.get(), federation_runtime.get(), config::read_switch(env, "CONCORDIA_NEXUS_USAGE"), log);
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//各自の Nexus から受けて見せる機能 (計画の決定 71)。旗は app/nexus_inbound.hpp
	std::unique_ptr<app::NexusInbound> nexus_inbound;
	try {
		app::NexusInbound::OpenDb open_db;
		if (kept_db_path) open_db = [&kept_db_path, &kept_db_options] { return lapilli::sqlite::Database::open(*kept_db_path, kept_db_options); };
		nexus_inbound = std::make_unique<app::NexusInbound>(app::read_nexus_inbound_options(env), open_db, log);
		nexus_inbound->connect(deps);
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//各自の Nexus の編集ゲートが読む事実 (計画の決定 88)。Cc は判定しない
	app::GateFactsOptions gate_options;
	gate_options.projects = project_codes.get();
	gate_options.org = org_store.get();
	gate_options.tables = config_tables.get();
	gate_options.env = &env;
	gate_options.prs = pr_records.get();
	gate_options.repositories = repository_admin.list;
	gate_options.local_pr_status = [&revisor_writer](const std::string& id) -> std::optional<std::string> {
		const auto target = pr::find_local_pr_by_id([&revisor_writer](const std::string& key) { return revisor_writer.get_local_pr(key); }, id);
		return target ? std::optional(target->status) : std::nullopt;
	};
	gate_options.now_ms = shared::now_ms;
	app::GateFacts gate_facts(std::move(gate_options));
	gate_facts.connect(deps, log);
	//動いているセッションとの会話 (計画の決定 83)。旗は CONCORDIA_SESSION_CHAT
	std::unique_ptr<app::SessionChatRuntime> session_chat;
	try {
		session_chat = std::make_unique<app::SessionChatRuntime>(env, log);
		session_chat->connect(deps, federation_runtime.get(), sso_config.has_value());
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//管制カードの催促 (計画の決定 28、P6a)。Discord の管制チャンネルへ REST で出す。持ち主の付いたカードは出さない
	std::optional<notify::DiscordNotifyConfig> discord_notify;
	try {
		//トークンとギルドは画面で保存した値 (discord_config) を先に見る (計画の決定 53)
		std::optional<settings::ConfigTables::Snapshot> stored_config;
		if (config_tables) stored_config = config_tables->snapshot();
		discord_notify = notify::read_discord_notify_env([&env, &stored_config](const char* name) {
			return stored_config ? settings::discord_env_with_db(*stored_config, env, name) : env.get(name);
		});
	} catch (const std::exception& error) {
		std::cerr << "concordia: discord: " << error.what() << "\n";
		return 2;
	}
	//Discord へ送った物の成否を控える (配達の点検。下で RelayHealth に渡す)
	const auto discord_sends = std::make_shared<relay_health::SendLog>(shared::now_ms, log);
	const std::function<void(const notify::DiscordCallNote&)> observe_discord = [discord_sends](const notify::DiscordCallNote& note) { discord_sends->observe(note); };
	if (discord_notify) discord_notify->rest.observe = observe_discord;
	std::unique_ptr<notify::DiscordRest> discord_rest;
	std::unique_ptr<shared::Periodic> reminders;
	if (discord_notify && !card_repo) {
		std::cerr << "concordia: CONCORDIA_DISCORD_ENABLED=1 needs CONCORDIA_DB_PATH (control card reminders)\n";
		return 2;
	}
	//Web Push (計画の決定 34、P6d)。CONCORDIA_WEB_PUSH=1 のときだけ。TS 版と同じ表と VAPID の鍵を使う
	//  きっかけは共有の管制カードが開いたときと催促 (TS 版のセッションのイベントは C++ 版に無い)
	std::unique_ptr<web_push::Runtime> web_push_runtime;
	try {
		web_push_runtime = web_push::create_runtime([&env](const char* name) { return env.get(name); }, log, kept_db_path, kept_db_options);
	} catch (const web_push::WebPushConfigError& error) {
		std::cerr << "concordia: web push: " << error.what() << "\n";
		return 2;
	}
	if (web_push_runtime) {
		auto* runtime = web_push_runtime.get();
		deps.web_push.repo = &runtime->repo();
		deps.web_push.policy = runtime->policy();
		deps.web_push.public_key = runtime->public_key();
		deps.web_push.now_seconds = [] { return shared::now_ms() / 1000; };
		//DB を指していれば card_repo もある (create_runtime は DB が無ければ起動を断る)
		card_repo->set_opened_listener([runtime](const control_cards::ControlCard& card) { runtime->card_opened(card); });
		std::cerr << "concordia: web push on (/v1/push; shared control cards opened and reminded)\n";
	}
	//Concordia の状態 (Discord の /stat と Slack の /concordia stat)。誰でもない人として読む (持ち主の付いたものは出さない)
	const std::string mode_label = config::mode_name(mode.mode);
	auto* cards_for_stat = card_repo.get();
	const std::function<notify::StatInputs()> read_stat = [&board, cards_for_stat, mode_label] {
		notify::StatInputs inputs;
		inputs.mode = mode_label;
		inputs.hub = board.snapshot(hub::Viewer{}, shared::now_ms());
		if (cards_for_stat) {
			std::size_t shared_cards = 0;
			for (const auto& card : cards_for_stat->list_open()) {
				if (!card.owner_user_id) ++shared_cards;
			}
			inputs.open_cards = shared_cards;
		}
		return inputs;
	};
	//Slack (計画の決定 35、P6e)。CONCORDIA_SLACK_ENABLED=1 のときだけ。設定は TS 版と同じ slack_config (優先) と env
	//  催促の写しを Hub のチャンネルへ。Socket Mode (/concordia) は CONCORDIA_SLACK_SOCKET_MODE=1 のときだけ。
	//  同じアプリで TS 版と両方が Socket Mode に繋ぐと slash がどちらかに配られるので、入れ替え (P10) までは本番で点けない
	std::unique_ptr<slack::Runtime> slack_runtime;
	try {
		auto slack_config = slack::load_slack_config([&env](const char* name) { return env.get(name); }, kept_db_path, kept_db_options,
			(std::filesystem::current_path() / "concordia.secret.key").string());
		if (slack_config) {
			slack::RuntimeOptions slack_options;
			slack_options.config = std::move(*slack_config);
			slack_options.read_stat = read_stat;
			slack_options.read_prs = [&pr_local_get] { return pr::slack_prs_reply(pr_local_get); };
			slack_options.log = log;
			slack_runtime = std::make_unique<slack::Runtime>(std::move(slack_options));
		} else if (env.get(slack::kEnableEnv) == std::optional<std::string>("1")) {
			std::cerr << "concordia: slack is turned off by slack_config.enabled\n";
		}
	} catch (const slack::SlackConfigError& error) {
		std::cerr << "concordia: slack: " << error.what() << "\n";
		return 2;
	}
	if (discord_notify) discord_rest = std::make_unique<notify::DiscordRest>(discord_notify->rest);
	deps.org.headquarters_rest = discord_rest.get();
	//外部エージェント宛て指令キューと Lictor の会話状況リレーの受け口。Cc を Muse の VM 内でローカル起動し、
	//  ワークフロー受付 → 指令キュー → Muse 側 hook が pending 行を検知してセッション起動、を成立させるための口。
	//  専用 DB の表と口を用意するのは CONCORDIA_INSTRUCTIONS=1 / CONCORDIA_SESSIONS=1 のときだけ立てる。
	//  既定は切 (TS 版と同じ表に書くので、入れ替えまでは本番で点けない)
	const auto read_flag = [&env](const char* name, bool& enabled) {
		const auto flag = env.get(name);
		if (flag && *flag != "1" && *flag != "0") {
			std::cerr << "concordia: " << name << " must be 1 or 0\n";
			return false;
		}
		enabled = flag == std::optional<std::string>("1");
		return true;
	};
	bool instructions_enabled = false;
	bool sessions_enabled = false;
	if (!read_flag("CONCORDIA_INSTRUCTIONS", instructions_enabled)) return 2;
	if (!read_flag("CONCORDIA_SESSIONS", sessions_enabled)) return 2;
	bool cron_agents = false;
	if (!read_flag("CONCORDIA_CRON_AGENTS", cron_agents)) return 2;
	if (instructions_enabled && (cron_agents || env.get("CONCORDIA_INSTRUCTIONS_PUBLIC_HOST"))) {
		std::cerr << "concordia: local Muse queue requires an isolated database and no public or cron intake\n";
		return 2;
	}
	if (instructions_enabled && !kept_db_path) {
		std::cerr << "concordia: CONCORDIA_INSTRUCTIONS=1 needs CONCORDIA_DB_PATH\n";
		return 2;
	}
	if (sessions_enabled && !kept_db_path) {
		std::cerr << "concordia: CONCORDIA_SESSIONS=1 needs CONCORDIA_DB_PATH\n";
		return 2;
	}
	//依頼窓口の配信先。muse のときは Actio + 連合台帳の代わりに指令キューへ積む (前提は下で確かめる)
	bool desk_delivery_muse = false;
	if (const auto delivery = env.get("CONCORDIA_DESK_DELIVERY")) {
		if (*delivery == "muse") desk_delivery_muse = true;
		else if (*delivery != "ledger") {
			std::cerr << "concordia: CONCORDIA_DESK_DELIVERY must be muse or ledger\n";
			return 2;
		}
	}
	//Muse の隔離運用で project_codes が空の時だけ初期候補を使う
	std::vector<desk::DeskProject> desk_project_seed;
	if (const auto seed = env.get("CONCORDIA_DESK_PROJECTS"); desk_delivery_muse && seed) {
		try {
			desk_project_seed = desk::parse_desk_projects_env(*seed);
		} catch (const std::exception& error) {
			std::cerr << "concordia: " << error.what() << "\n";
			return 2;
		}
	}
	std::unique_ptr<agent_instructions::InstructionRepository> instruction_repo;
	std::unique_ptr<sessions::SessionRepository> session_repo;
	if (instructions_enabled || sessions_enabled) {
		try {
			if (instructions_enabled) {
				auto instruction_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
				agent_instructions::ensure_instruction_schema(instruction_db);
				instruction_repo = std::make_unique<agent_instructions::InstructionRepository>(std::move(instruction_db));
			}
			if (sessions_enabled) {
				auto session_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
				sessions::ensure_session_schema(session_db);
				session_repo = std::make_unique<sessions::SessionRepository>(std::move(session_db));
			}
		} catch (const std::exception& error) {
			std::cerr << "concordia: instructions/sessions: " << error.what() << "\n";
			return 2;
		}
	}
	if (instruction_repo) {
		deps.instructions.repo = instruction_repo.get();
		deps.instructions.log = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		std::cerr << "concordia: agent instructions on (/v1/instructions; register is loopback only)\n";
	}
	if (session_repo) {
		deps.sessions.repo = session_repo.get();
		deps.sessions.now_ms = shared::now_ms;
		deps.sessions.log = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		std::cerr << "concordia: sessions on (/v1/sessions, /v1/stat, /v1/monitor/conflicts, ws /ws; no chat/delegation)\n";
	}
	//依頼窓口 (計画の決定 44、P7h)。DB があれば desk_requests を TS 版の移行と同じ形で作るか確かめ、読む口を立てる。
	//  受付 (新しい依頼)・人の操作・振り分け (Actio への登録と連合のタスク台帳への積み)・Discord の窓口は CONCORDIA_DESK=1 のときだけ。
	//  TS 版と同じ desk_requests・discord_config に書くので、入れ替え (P10) までは既定で止める。Cc は LLM のセッションを起こさない
	bool desk_enabled = false;
	{
		const auto flag = env.get("CONCORDIA_DESK");
		if (flag && *flag != "1" && *flag != "0") {
			std::cerr << "concordia: CONCORDIA_DESK must be 1 or 0\n";
			return 2;
		}
		desk_enabled = flag == std::optional<std::string>("1");
		if (desk_enabled && !kept_db_path) {
			std::cerr << "concordia: CONCORDIA_DESK=1 needs CONCORDIA_DB_PATH\n";
			return 2;
		}
	}
	if (desk_delivery_muse && (!desk_enabled || !instructions_enabled)) {
		std::cerr << "concordia: CONCORDIA_DESK_DELIVERY=muse needs CONCORDIA_DESK=1 and CONCORDIA_INSTRUCTIONS=1\n";
		return 2;
	}
	std::unique_ptr<app::DeskRuntime> desk_runtime;
	if (kept_db_path) {
		app::DeskRuntimeDeps desk_deps;
		desk_deps.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
		desk_deps.enabled = desk_enabled;
		if (desk_delivery_muse) {
			desk_deps.muse = instruction_repo.get();
			desk_deps.muse_projects = std::move(desk_project_seed);
		}
		desk_deps.env = &env;
		desk_deps.web_base = sso_config ? "https://" + sso_config->public_host : "http://" + host + ":" + std::to_string(port);
		desk_deps.projects = project_codes.get();
		desk_deps.ledger = federation_runtime ? &federation_runtime->ledger() : nullptr;
		desk_deps.cards = card_repo.get();
		desk_deps.actio = actio_runtime.get();
		if (discord_notify && discord_notify->gateway) desk_deps.guild_id = discord_notify->guild_id;
		desk_deps.rest = discord_rest.get();
		try {
			desk_runtime = std::make_unique<app::DeskRuntime>(std::move(desk_deps));
		} catch (const std::exception& error) {
			std::cerr << "concordia: " << error.what() << "\n";
			return 2;
		}
		deps.desk.service = &desk_runtime->service();
	}
	deps.desk.cards = card_repo.get();
	deps.desk.mode = mode;
	deps.desk.now_ms = shared::now_ms;
	deps.desk.log = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
	deps.desk.on_change = [desk = desk_runtime.get()](const desk::DeskRequest& request) {
		if (desk) desk->changed(request);
	};
	if (card_repo && (discord_notify || web_push_runtime || slack_runtime)) {
		auto* repo = card_repo.get();
		auto* rest = discord_rest.get();
		const auto warn = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		web_push::ReminderFanout fanout;
		fanout.warn = warn;
		if (discord_notify) {
			const std::string channel = discord_notify->control_channel_id;
			auto* desk_thread = desk_runtime ? desk_runtime->discord() : nullptr;
			fanout.discord = [rest, channel, warn, desk_thread](const control_cards::ReminderInput& input) -> std::optional<std::string> {
				//個人のカード (持ち主付き) は共有のチャンネルに出さない。見る口は持ち主と管理者だけ (M7)
				if (input.card.owner_user_id) return std::nullopt;
				//依頼のカードは依頼スレッドへ (担当者だけをメンション)。スレッドが無ければ管制チャンネルへ
				if (desk_thread) {
					try {
						if (auto delivered = desk_thread->remind(input)) return delivered;
					} catch (const std::exception& error) {
						warn("desk reminder failed card=" + input.card.id + ": " + error.what());
					}
				}
				//管制チャンネルへはメンションしない (TS 版と同じ。担当者は本文に名前で出る)
				const auto sent = rest->send_message(channel, input.text);
				if (!sent.ok) {
					warn("control card reminder to discord failed card=" + input.card.id + ": " + sent.error);
					return std::nullopt;
				}
				return std::string("control-channel");
			};
		}
		if (slack_runtime) {
			auto* runtime = slack_runtime.get();
			//持ち主の付いたカードは post_reminder が出さない
			fanout.slack = [runtime](const control_cards::ReminderInput& input) { return runtime->post_reminder(input); };
		}
		if (web_push_runtime) {
			auto* runtime = web_push_runtime.get();
			fanout.push = [runtime](const web_push::Notification& notification) { return runtime->notify(notification); };
		}
		auto deliver = web_push::make_reminder_delivery(std::move(fanout));
		reminders = std::make_unique<shared::Periodic>("control card reminders", std::chrono::milliseconds(control_cards::kReminderTickMs),
			[repo, deliver, warn] {
				control_cards::run_reminders(control_cards::ReminderPorts{*repo, deliver, shared::now_ms, control_cards::is_quiet_hours_local, warn});
			},
			warn);
		if (discord_notify) std::cerr << "concordia: control card reminders go to the Discord control channel\n";
		if (slack_runtime) std::cerr << "concordia: control card reminders go to the Slack hub channel\n";
		if (web_push_runtime) std::cerr << "concordia: control card reminders go to web push subscribers\n";
	}
	//サービスの稼働の表 (計画の決定 29、P6b)。Excubitor の観測を Discord のチャンネルの投稿へ 1 分ごとに書き換える
	std::unique_ptr<notify::DiscordConfigRepository> discord_config;
	std::unique_ptr<service_status::StatusClient> status_client;
	std::unique_ptr<service_status::StatusPublisher> status_publisher;
	std::unique_ptr<shared::Periodic> status_channel;
	std::unique_ptr<notify::SubsidiaryStatusChannels> subsidiary_status;
	std::unique_ptr<shared::Periodic> subsidiary_status_channels;
	std::unique_ptr<teams::TeamDiscord> team_discord;
	//子会社の稼働の表 (計画の決定 60)。TS 版の子会社の Bot と同じ台帳とチャンネルを使うので、入れ替え (P10) までは既定で切
	bool subsidiary_status_enabled = false;
	try {
		subsidiary_status_enabled = config::read_switch(env, "CONCORDIA_SUBSIDIARY_STATUS");
		if (subsidiary_status_enabled && (!org_store || !pr_secret_box)) {
			throw std::runtime_error("CONCORDIA_SUBSIDIARY_STATUS=1 needs CONCORDIA_MODE=org, CONCORDIA_DB_PATH and the secret key");
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	const bool headquarters_status = discord_notify && discord_notify->status_channel_id;
	if (headquarters_status || org_store) {
		try {
			auto config_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
			notify::ensure_discord_config_schema(config_db);
			discord_config = std::make_unique<notify::DiscordConfigRepository>(std::move(config_db));
		} catch (const std::exception& error) {
			std::cerr << "concordia: database: " << error.what() << "\n";
			return 2;
		}
		const std::string excubitor_url = excubitor::excubitor_base_url([&env](const char* name) { return env.get(name); });
		status_client = std::make_unique<service_status::StatusClient>(
			[excubitor_url] {
				return service_status::read_excubitor_mesh(excubitor_url,
					[](const lapilli::http::ClientRequest& r) { return lapilli::http::fetch(r); });
			},
			shared::now_ms);
	}
	const auto status_nonce = [] {
		auto id = shared::random_uuid();
		id.erase(std::remove(id.begin(), id.end(), '-'), id.end());
		return id.substr(0, 24);
	};
	if (org_store) {
		deps.service_status.org_mode = true;
		deps.service_status.write_enabled = org_write;
		deps.service_status.store = org_store.get();
		deps.service_status.config = notify::discord_status_store(*discord_config);
		deps.service_status.read = [client = status_client.get()] { return client->get(); };
		deps.service_status.now = [] { return static_cast<double>(shared::now_ms()); };
	}
	//チームの Discord の機能 (計画の決定 61)。TS 版の Bot と同じチャンネルと表に書くので、入れ替え (P10) までは既定で切
	try {
		if (config::read_switch(env, "CONCORDIA_TEAM_DISCORD")) {
			if (!org_store || !discord_config || !discord_notify || !discord_notify->guild_id || !staff_repo) {
				throw std::runtime_error("CONCORDIA_TEAM_DISCORD=1 needs CONCORDIA_MODE=org, CONCORDIA_DB_PATH, CONCORDIA_DISCORD_ENABLED=1 and CONCORDIA_DISCORD_GATEWAY=1");
			}
			teams::RuntimeDeps team_deps;
			team_deps.store = org_store.get();
			team_deps.clock = deps.org.clock;
			team_deps.config = discord_config.get();
			team_deps.log = log;
			team_deps.viewers = [repo = staff_repo.get()] {
				teams::ManagementViewers out;
				for (const auto& member : repo->list(staff::Platform::discord)) {
					if (member.role != staff::StaffRole::staff) out.push_back(member.platform_user_id);
				}
				std::sort(out.begin(), out.end());
				return out;
			};
			team_deps.guild_for = [store = org_store.get(), box = pr_secret_box.get(), rest = discord_notify->rest, guild_id = *discord_notify->guild_id](
									  const std::optional<std::string>& subsidiary_id) -> std::optional<teams::Guild> {
				if (!subsidiary_id) return teams::Guild(std::make_shared<const notify::DiscordRest>(rest), guild_id);
				const auto row = org::find_subsidiary(*store, *subsidiary_id);
				if (!row || row->at("enabled") != 1 || row->at("platform") != "discord" || row->at("mode") != "subsidiary") return std::nullopt;
				const auto guild = org::text_of(*row, "guild_id");
				if (!guild || !notify::is_snowflake(*guild)) return std::nullopt;
				auto own = rest;
				own.token = deploy::read_discord_setting(org::text_of(*row, "bot_token_enc"), box).value_or(rest.token);
				return teams::Guild(std::make_shared<const notify::DiscordRest>(std::move(own)), *guild);
			};
			team_discord = std::make_unique<teams::TeamDiscord>(std::move(team_deps));
			deps.org.team_discord = team_discord.get();
			//名簿の役職が変わったら「管理」の面を見られる人を合わせ直す
			deps.staff.access_changed = [runtime = team_discord.get()](staff::Platform platform) {
				if (platform == staff::Platform::discord) runtime->staff_changed();
			};
			std::cerr << "concordia: team discord on (layouts, roles, goals and cards)\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	if (subsidiary_status_enabled) {
		notify::SubsidiaryStatusChannels::Deps channels;
		channels.targets = [store = org_store.get(), box = pr_secret_box.get(), headquarters_token = discord_notify ? discord_notify->rest.token : std::string()] {
			std::vector<notify::SubsidiaryStatusTarget> out;
			for (const auto& row : org::list_subsidiaries(*store)) {
				if (row.at("enabled") != 1 || row.at("platform") != "discord") continue;
				//TS 版の子会社の Bot は本社と同じトークンで動く。個別のトークンがあればそれを使う
				const auto token = deploy::read_discord_setting(org::text_of(row, "bot_token_enc"), box);
				if (token || !headquarters_token.empty()) out.push_back({row.at("id").get<std::string>(), token.value_or(headquarters_token)});
			}
			return out;
		};
		channels.rest = [observe_discord](const std::string& token) { return notify::DiscordRest({std::string(notify::kDiscordApiBase), token, observe_discord}); };
		channels.config = notify::discord_status_store(*discord_config);
		channels.read = [client = status_client.get()] { return client->get(); };
		channels.new_nonce = status_nonce;
		channels.now = [] { return static_cast<double>(shared::now_ms()); };
		channels.warn = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		subsidiary_status = std::make_unique<notify::SubsidiaryStatusChannels>(std::move(channels));
		subsidiary_status_channels = std::make_unique<shared::Periodic>("subsidiary service status", std::chrono::milliseconds(60000),
			[status = subsidiary_status.get()] { status->refresh(); }, [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; }, true);
		std::cerr << "concordia: service status goes to the subsidiaries' Discord status channels\n";
	}
	if (headquarters_status) {
		status_publisher = std::make_unique<service_status::StatusPublisher>(notify::discord_status_store(*discord_config),
			notify::discord_status_port(*discord_rest, *discord_notify->status_channel_id), status_nonce);
		const auto warn = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		auto* client = status_client.get();
		auto* publisher = status_publisher.get();
		status_channel = std::make_unique<shared::Periodic>("service status channel", std::chrono::milliseconds(60000),
			[client, publisher, store = notify::discord_status_store(*discord_config), warn] {
				notify::refresh_status_channel(notify::StatusChannelPorts{
					[client] { return client->get(); }, *publisher, store,
					[] { return static_cast<double>(shared::now_ms()); }, warn});
			},
			warn, true);
		std::cerr << "concordia: service status goes to the Discord status channel\n";
	}
	//PR キューのチャンネル (TS 版 bot.ts の refreshPrQueue)。CONCORDIA_DISCORD_PR_QUEUE_REFRESH_MIN が 1 以上で、
	//  discord_config の pr_queue_channel_id が決まっているときだけ。起動から 1 秒後と、その後は決めた分ごと・行が変わったとき
	std::int64_t pr_queue_minutes = 0;
	try {
		pr_queue_minutes = pr::read_queue_refresh_minutes(env.get("CONCORDIA_DISCORD_PR_QUEUE_REFRESH_MIN"));
	} catch (const std::invalid_argument& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	std::unique_ptr<notify::DiscordConfigRepository> pr_queue_config;
	std::unique_ptr<pr::SessionChannels> pr_session_channels;
	if (pr_queue_minutes > 0 && (!discord_notify || !pr_records)) {
		std::cerr << "concordia: CONCORDIA_DISCORD_PR_QUEUE_REFRESH_MIN is ignored (needs CONCORDIA_DISCORD_ENABLED=1 and CONCORDIA_DB_PATH)\n";
	} else if (pr_queue_minutes > 0) {
		try {
			auto config_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
			notify::ensure_discord_config_schema(config_db);
			pr_queue_config = std::make_unique<notify::DiscordConfigRepository>(std::move(config_db));
			pr_session_channels = std::make_unique<pr::SessionChannels>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options));
		} catch (const std::exception& error) {
			std::cerr << "concordia: database: " << error.what() << "\n";
			return 2;
		}
		const auto channel_id = pr_queue_config->get(pr::kPrQueueChannelKey);
		if (!channel_id || channel_id->empty()) {
			std::cerr << "concordia: pr-queue channel refresh disabled (discord_config pr_queue_channel_id is not set)\n";
		} else {
			pr::QueueChannelRefresh refresh;
			refresh.repo = pr_records.get();
			refresh.ports = pr::discord_queue_channel_ports(*discord_rest, *pr_queue_config);
			auto* channels = pr_session_channels.get();
			refresh.channel_for = [channels](const std::string& session) { return channels->channel_for(session); };
			refresh.now_sec = [] { return shared::now_ms() / 1000; };
			refresh.warn = log;
			pr_queue_channel = std::make_unique<shared::Periodic>("pr-queue channel", std::chrono::minutes(pr_queue_minutes),
				std::chrono::milliseconds(1000), [refresh] { pr::refresh_queue_channel(refresh); }, log);
			std::cerr << "concordia: pr-queue channel refresh on (every " << pr_queue_minutes << " min)\n";
		}
	}
	//審査の掲示 (Test Forum、計画の決定 45、P7i)。CONCORDIA_DISCORD_TEST_FORUM=1 のときだけ。TS 版と同じ discord_test_surfaces と
	//  discord_config の test_forum_id を使うので、入れ替え (P10) までは既定で止める。Discord (CONCORDIA_DISCORD_ENABLED=1) と DB が要る。
	//  起動から 1 秒後・CONCORDIA_DISCORD_TEST_FORUM_RECONCILE_SEC ごと (既定 300、0 で定期は止める)・Revisor の知らせとマージと取り下げのたびに同期する。
	//  閉じた投稿の一括削除は POST /v1/discord/test-forum/purge-closed で受け、別の糸で消す
	std::unique_ptr<notify::DiscordConfigRepository> test_forum_config;
	std::unique_ptr<notify::TestSurfaceRepository> test_surfaces;
	//審査レポートの受領の台帳と、マージのボタン (計画の決定 46、P7j。審査の掲示が on のときだけ)
	std::unique_ptr<notify::ReviewReportReceiptRepository> review_receipts;
	std::shared_ptr<notify::TestForumButtonDeps> test_forum_buttons;
	std::unique_ptr<pr::TestWorkflowClient> test_forum_source;
	std::unique_ptr<shared::Periodic> test_forum_sync;
	std::unique_ptr<shared::Periodic> test_forum_purge;
	const auto test_forum_purge_requested = std::make_shared<std::atomic<bool>>(false);
	{
		const auto flag = env.get("CONCORDIA_DISCORD_TEST_FORUM");
		if (flag && *flag != "1" && *flag != "0") {
			std::cerr << "concordia: CONCORDIA_DISCORD_TEST_FORUM must be 1 or 0\n";
			return 2;
		}
		std::int64_t reconcile_sec = 0;
		try {
			reconcile_sec = notify::read_test_forum_reconcile_sec(env.get("CONCORDIA_DISCORD_TEST_FORUM_RECONCILE_SEC"));
		} catch (const std::invalid_argument& error) {
			std::cerr << "concordia: " << error.what() << "\n";
			return 2;
		}
		if (flag == std::optional<std::string>("1")) {
			if (!discord_rest || !kept_db_path) {
				std::cerr << "concordia: CONCORDIA_DISCORD_TEST_FORUM=1 needs CONCORDIA_DISCORD_ENABLED=1 and CONCORDIA_DB_PATH\n";
				return 2;
			}
			try {
				auto config_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
				notify::ensure_discord_config_schema(config_db);
				test_forum_config = std::make_unique<notify::DiscordConfigRepository>(std::move(config_db));
				auto surfaces_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
				notify::ensure_test_surface_schema(surfaces_db);
				test_surfaces = std::make_unique<notify::TestSurfaceRepository>(std::move(surfaces_db));
				auto receipts_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
				notify::ensure_review_report_schema(receipts_db);
				review_receipts = std::make_unique<notify::ReviewReportReceiptRepository>(std::move(receipts_db));
			} catch (const std::exception& error) {
				std::cerr << "concordia: database: " << error.what() << "\n";
				return 2;
			}
			const auto forum_id = test_forum_config->get(notify::kTestForumConfigKey);
			if (!forum_id || forum_id->empty()) {
				std::cerr << "concordia: test forum disabled (discord_config test_forum_id is not set)\n";
			} else {
				pr::TestWorkflowClientOptions workflow_options;
				workflow_options.find = [find_revisor] { return find_revisor("revisor"); };
				workflow_options.token = [revisor_config_ptr, revisor_secret_box]() -> std::string {
					if (!revisor_config_ptr) return {};
					try {
						return pr::resolve_revisor_workflow_token(revisor_config_ptr->get(pr::kRevisorWorkflowTokenKey), revisor_secret_box).token;
					} catch (const std::exception&) {
						return {};
					}
				};
				test_forum_source = std::make_unique<pr::TestWorkflowClient>(std::move(workflow_options));
				notify::TestForumSyncDeps sync;
				sync.source = test_forum_source->source();
				sync.surfaces = test_surfaces.get();
				sync.adapter = notify::test_forum_discord_adapter(notify::rest_forum_port(*discord_rest), *forum_id, review_receipts.get());
				sync.info = log;
				sync.warn = log;
				//同期の理由 (ログだけ): 最初の回は boot、合図の後は notice、ほかは periodic
				const auto first_run = std::make_shared<std::atomic<bool>>(true);
				const auto noticed = std::make_shared<std::atomic<bool>>(false);
				const auto interval = reconcile_sec > 0 ? std::chrono::milliseconds(reconcile_sec * 1000) : std::chrono::milliseconds(std::chrono::hours(24 * 365));
				test_forum_sync = std::make_unique<shared::Periodic>("test forum reconcile", interval, std::chrono::milliseconds(notify::kTestForumBootDelayMs),
					[sync, first_run, noticed] {
						const char* reason = first_run->exchange(false) ? "boot" : noticed->exchange(false) ? "notice" : "periodic";
						notify::run_test_forum_sync(sync, reason);
					},
					log);
				auto* surfaces = test_surfaces.get();
				const auto purge_port = notify::rest_forum_port(*discord_rest);
				test_forum_purge = std::make_unique<shared::Periodic>("test forum purge", std::chrono::hours(24),
					[purge_port, surfaces, test_forum_purge_requested, log] {
						if (!test_forum_purge_requested->exchange(false)) return;
						notify::purge_closed_test_threads(purge_port, *surfaces, log, log);
					},
					log);
				auto* client = test_forum_source.get();
				auto* sync_ptr = test_forum_sync.get();
				*local_pr_changed = [client, sync_ptr, noticed] {
					client->invalidate_reads();
					noticed->store(true);
					sync_ptr->trigger();
				};
				//マージのボタン (Gateway の部品の押下)。押せる人は P7e と同じ merge_pr の認可 (社員名簿の管理職以上と持ち主)
				if (discord_notify && discord_notify->gateway && discord_notify->guild_id) {
					auto buttons = std::make_shared<notify::TestForumButtonDeps>();
					buttons->guild_id = *discord_notify->guild_id;
					buttons->responder = notify::rest_component_responder(*discord_rest);
					auto& merge = buttons->merge;
					merge.surfaces = surfaces;
					merge.revisor.list = [&revisor_writer] {
						std::vector<notify::MergeTargetPr> out;
						for (const auto& pr : revisor_writer.list_local_pr_summaries()) out.push_back(notify::MergeTargetPr{pr.id, pr.repository, pr.number, pr.status});
						return out;
					};
					merge.revisor.merge = [&revisor_writer](const std::string& id) { revisor_writer.merge_local_pr(id); };
					merge.revisor.get = [&revisor_writer](const std::string& id) -> std::optional<notify::MergeTargetPr> {
						const auto target = revisor_writer.get_local_pr(id);
						if (!target) return std::nullopt;
						return notify::MergeTargetPr{target->id, target->repository, 0, target->status};
					};
					auto* roster = staff_repo.get();
					const auto authority = staff::bind_input_authority(staff::read_owner_principal(env));
					merge.is_merge_user_allowed = [roster, authority](const std::string& user_id) {
						const auto role = roster ? roster->role_of(staff::Platform::discord, user_id) : std::nullopt;
						return staff::authorize_staff_capability(role, authority, staff::Platform::discord, user_id, staff::StaffCapability::merge_pr).allowed;
					};
					merge.ui = notify::test_forum_surface_ui(notify::rest_forum_port(*discord_rest));
					merge.info = log;
					merge.warn = log;
					test_forum_buttons = std::move(buttons);
				}
				if (reconcile_sec == 0) std::cerr << "concordia: test-forum periodic reconcile disabled\n";
				std::cerr << "concordia: test forum on" << (reconcile_sec > 0 ? " (every " + std::to_string(reconcile_sec) + " s)" : std::string()) << "\n";
			}
		}
	}
	//Actio のタスクの一覧 (計画の決定 39、P7c)。範囲ごとの写しを 1 本の糸で読み直す (TS 版 ActioOverviewCache)
	auto overview_client = std::make_shared<actio::WorkflowClient>(actio_runtime->request(),
		[](const std::string& message) { std::cerr << "concordia: actio: " << message << "\n"; });
	taskflow::OverviewCache overview_cache(shared::now_ms, [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; });
	{
		auto bindings = actio_runtime->binding_reader();
		auto* cache = &overview_cache;
		deps.taskflow.overview = [cache, bindings, overview_client](const taskflow::OverviewQuery& query) {
			return taskflow::read_overview(*cache, bindings, [overview_client](const actio::Binding& b) { return overview_client->list_for_overview(b); },
				query, shared::now_ms() / 1000);
		};
	}
	//Actio の棚卸しと確認チェックシート (計画の決定 39、P7c)。CONCORDIA_ACTIO_TRIAGE=1 のときだけ。DB が要る。
	//  整理案は管制カード (actio-triage:<日付>) にする。Discord が有効なら TS 版と同じ報告チャンネル (discord_config の
	//  houkoku_channel_id) へ 1 日 1 回の知らせと結果を REST で出す
	std::unique_ptr<taskflow::TriageRepository> triage_repo;
	std::unique_ptr<notify::DiscordConfigRepository> triage_config;
	std::unique_ptr<taskflow::TriageRuntime> triage_runtime;
	{
		const auto flag = env.get("CONCORDIA_ACTIO_TRIAGE");
		if (flag && *flag != "1" && *flag != "0") {
			std::cerr << "concordia: CONCORDIA_ACTIO_TRIAGE must be 1 or 0\n";
			return 2;
		}
		if (flag == std::optional<std::string>("1")) {
			if (!kept_db_path || !card_repo) {
				std::cerr << "concordia: CONCORDIA_ACTIO_TRIAGE=1 needs CONCORDIA_DB_PATH\n";
				return 2;
			}
			try {
				auto triage_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
				taskflow::ensure_triage_schema(triage_db);
				triage_repo = std::make_unique<taskflow::TriageRepository>(std::move(triage_db));
				if (discord_notify) {
					auto config_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
					notify::ensure_discord_config_schema(config_db);
					triage_config = std::make_unique<notify::DiscordConfigRepository>(std::move(config_db));
				}
			} catch (const std::exception& error) {
				std::cerr << "concordia: database (actio triage): " << error.what() << "\n";
				return 2;
			}
			const auto warn = [](const std::string& message) { std::cerr << "concordia: actio triage: " << message << "\n"; };
			taskflow::TriageRuntimeOptions triage_options;
			triage_options.repository = triage_repo.get();
			{
				auto bindings = actio_runtime->binding_reader();
				triage_options.bindings = [bindings] { return bindings(std::nullopt); };
			}
			auto client = overview_client;
			triage_options.client.list = [client](const actio::Binding& b, const std::function<void()>& check) { return client->list_for_triage(b, check); };
			triage_options.client.cancel = [client](const actio::Binding& b, const taskflow::TriageCancellation& p, const std::string& marker) {
				return client->cancel_triaged_task(b, p, marker);
			};
			triage_options.client.record = [client](const actio::Binding& b, const taskflow::TriageTarget& t,
											   const taskflow::ConfirmationDecision& d, const std::function<bool()>& owns) {
				return client->record_confirmation(b, t, d, owns);
			};
			triage_options.enabled = true;
			triage_options.now = shared::now_ms;
			triage_options.warn = warn;
			triage_options.new_id = shared::random_uuid;
			triage_options.cards = card_repo.get();
			if (sso_config) triage_options.web_base = "https://" + sso_config->public_host;
			if (discord_notify && triage_config) {
				auto* rest = discord_rest.get();
				auto* config = triage_config.get();
				triage_options.post = [rest, warn](const std::string& channel, const std::string& content) {
					const auto sent = rest->send_message(channel, content);
					if (!sent.ok) warn("discord post failed: " + sent.error);
					return sent.ok;
				};
				triage_options.channel_id = [config] { return config->get("houkoku_channel_id"); };
			}
			const bool triage_notice = static_cast<bool>(triage_options.post);
			triage_runtime = std::make_unique<taskflow::TriageRuntime>(std::move(triage_options));
			deps.taskflow.triage = http::triage_api(triage_runtime.get());
			deps.taskflow.runtime = triage_runtime.get();
			deps.taskflow.cards = card_repo.get();
			std::cerr << "concordia: actio triage on (08:00 JST daily, proposals become control cards"
					  << (triage_notice ? ", notice to the Discord report channel" : "") << ")\n";
		}
	}
	//Discord のチャット中継 (計画の決定 33、P6c)。CONCORDIA_DISCORD_CHAT_RELAY=1 のときだけ。Gateway と DB と鍵が要る
	//  TS 版と同じ Bot で両方が Gateway に繋ぐと同じ発言を両方が転送するので、入れ替え (P10) までは本番で点けない
	std::unique_ptr<chat_relay::Runtime> chat_relay_runtime;
	try {
		chat_relay_runtime = chat_relay::create_runtime([&env](const char* name) { return env.get(name); }, log,
			(std::filesystem::current_path() / "concordia.secret.key").string(), discord_notify && discord_notify->gateway,
			discord_notify ? discord_notify->guild_id : std::nullopt, discord_rest.get());
	} catch (const chat_relay::ChatRelayConfigError& error) {
		std::cerr << "concordia: discord chat relay: " << error.what() << "\n";
		return 2;
	}
	if (chat_relay_runtime) {
		auto* runtime = chat_relay_runtime.get();
		deps.discord_chat_relay.settings = &runtime->settings();
		deps.discord_chat_relay.targets = [runtime] { return runtime->targets(); };
	}
	excubitor::ServiceWork* const service_work = chain_runtime ? &chain_runtime->excubitor() : nullptr;
	const std::vector<excubitor::Work> unfinished = service_work ? service_work->pending() : std::vector<excubitor::Work>{};
	//再起動の前に待っていた人へは、もう答えられない。続きの結果は管制チャンネルに出す
	const std::function<void(const std::string&, const std::string&)> tell_resumed = [rest = discord_rest.get(),
		control = discord_notify ? discord_notify->control_channel_id : std::string()](const std::string& channel, const std::string& text) {
		std::cerr << "concordia: resumed work finished\n";
		if (rest == nullptr) return;
		const auto sent = rest->send_message(channel.empty() ? control : channel, "Concordia が再起動する前の仕事の続き:\n" + text);
		if (!sent.ok) std::cerr << "concordia: resumed work result not posted: " << sent.error << "\n";
	};
	if (chain_runtime && chain_runtime->revisor() != nullptr) {
		//Revisor に頼んだ仕事が終わった。待っていた人が受け取ったマージは、その人の側が後の処理まで済ませている
		*revisor_settled = [merged_notice, local_pr_changed, buttons = test_forum_buttons, rest = discord_rest.get(),
			control = discord_notify ? discord_notify->control_channel_id : std::string()](const pr::RevisorSettled& settled) {
			if (settled.what == pr::RevisorSettled::What::merge && settled.waited) return;
			if (settled.merged) merged_notice();
			else if (*local_pr_changed) (*local_pr_changed)();
			const auto text = pr::describe_settled(settled);
			if (text.empty() || (buttons && notify::settle_late_merge(settled, buttons->merge)) || rest == nullptr) return;
			if (const auto sent = rest->send_message(control, text); !sent.ok) std::cerr << "concordia: merge result not posted: " << sent.error << "\n";
		};
		chain_runtime->revisor()->resume();
	}
	//Excubitor に頼んだ計算の仕事。C++ 版にはまだ頼む側 (AWS・Colab・OS 別のビルドの機能) が無いので、終わりはログにだけ出る
	if (chain_runtime && chain_runtime->compute() != nullptr) chain_runtime->compute()->resume();
	//確認と試験の占有 (P7f、計画の決定 42)
	//  確認の状態機械。起動・停止は必ず Excubitor 経由 (main 版と develop 版を同時に動かさない)。確認の操作は 1 本の列で順に答える
	std::unique_ptr<release::ConfirmService> confirm_service;
	std::unique_ptr<http::SlowLane> release_lane;
	if (confirm_repo) {
		release::ConfirmServiceDeps confirm_deps;
		confirm_deps.repo = confirm_repo.get();
		confirm_deps.separate_approver = separate_flag == std::optional<std::string>("1");
		confirm_deps.control = [&actio_excubitor](const std::string& code, excubitor::ServiceAction action) {
			std::cerr << "concordia: release/confirm: excubitor control service=" << code << " action=" << excubitor::service_action_name(action) << "\n";
			return actio_excubitor.control(code, action, excubitor::kConfirmEntry);
		};
		confirm_deps.work = service_work;
		confirm_deps.is_alive = [&actio_excubitor](const std::string& code, std::int64_t since_ms) -> std::optional<bool> {
			const auto last = actio_excubitor.last_liveness(code);
			if (!last || (last->ok && last->at_ms < since_ms)) return std::nullopt;
			return last->ok;
		};
		confirm_deps.is_running = [&actio_excubitor](const std::string& code) -> std::optional<bool> {
			const auto service = actio_excubitor.find_service(code, 10000);
			if (!service) return std::nullopt;
			if (service->state == "running" || service->state == "healthy") return true;
			if (service->state == "stopped" || service->state == "crashed") return false;
			return std::nullopt;
		};
		confirm_deps.workspace_roots = workspace_roots;
		confirm_deps.complete_task = [release_actio, release_bindings](const std::string& repo_name, const std::string& reference) {
			static const std::regex kReference("^actio:([A-Za-z0-9-]+)$");
			std::smatch match;
			if (!std::regex_match(reference, match, kReference)) throw std::runtime_error("Actio task reference required");
			const auto binding = release::select_confirm_binding(release_bindings(actio::BindingScope::project(lapilli::text::ascii_lower(repo_name))), repo_name);
			release_actio->set_status(binding, match[1].str(), "done");
		};
		confirm_deps.log = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		confirm_service = std::make_unique<release::ConfirmService>(std::move(confirm_deps));
		if (test_workflow) release_lane = std::make_unique<http::SlowLane>(1, 8);
		for (const auto& work : unfinished) {
			if (!release_lane) break;
			(void)release_lane->post([service = confirm_service.get(), work, tell_resumed, changed = &release_changed] {
				const auto resumed = service->resume(work);
				if (!resumed || resumed->result.stopped) return;
				if (*changed) (*changed)();
				tell_resumed({}, "/confirm " + resumed->action + " " + resumed->service_code + "\n" + resumed->result.message);
			});
		}
	}
	//  管制カード「確認待ち」(confirm-pending) と交通整備 (testing-conflict)。期限切れ (1 時間) の宣言を閉じてから写す (1 分ごと)
	std::unique_ptr<shared::Periodic> release_cards;
	if (test_workflow && (claims_repo || confirm_repo)) {
		auto* claims = claims_repo.get();
		auto* confirms = confirm_repo.get();
		auto* cards = card_repo.get();
		release_cards = std::make_unique<shared::Periodic>("testing claims and confirm cards", std::chrono::milliseconds(60000),
			[claims, confirms, cards] {
				const auto now = shared::now_ms();
				if (claims) {
					const auto expired = claims->expire(now / 1000);
					for (const auto& claim : expired) {
						std::cerr << "concordia: testing claim expired service=" << claim.service << " session=" << claim.session_id << "\n";
					}
				}
				if (cards) release::sync_release_cards(*cards, claims, confirms, shared::random_uuid, now);
			},
			[](const std::string& message) { std::cerr << "concordia: " << message << "\n"; }, true);
		release_changed = [periodic = release_cards.get()] { periodic->trigger(); };
	}
	http::TestingRouteDeps testing_deps;
	testing_deps.workflow_enabled = test_workflow;
	testing_deps.claims = claims_repo.get();
	testing_deps.confirm = confirm_service.get();
	testing_deps.now_ms = shared::now_ms;
	testing_deps.log = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
	testing_deps.on_changed = [&release_changed] {
		if (release_changed) release_changed();
	};
	if (test_workflow && discord_notify && discord_rest) {
		//TS 版は両方のセッションへ inject した文を、C++ 版は管制チャンネルへ 1 通にまとめて出す (メンションはしない)
		testing_deps.on_conflict = [rest = discord_rest.get(), channel = discord_notify->control_channel_id](const std::string& service,
										 const std::string& claimer, const std::string& note, const std::vector<checkouts::TestClaim>& conflicts) {
			const auto sent = rest->send_message(channel,
				checkouts::conflict_text_for_holder(service, claimer, note) + "\n" + checkouts::conflict_text_for_claimer(service, conflicts));
			if (!sent.ok) std::cerr << "concordia: testing conflict notice to discord failed: " << sent.error << "\n";
		};
	}
	//配備とリリースの知らせ (P7g、計画の決定 43)。TS 版と同じ台帳 (service_deployment_ledger など) に書き、同じチャンネルへ出すので、
	//  入れ替え (P10) までは既定で止める
	//  CONCORDIA_DEPLOY_NOTICES=1: POST /v1/events/service-deployed|release-published|package-updates を受け、Cc 自身の配備を
	//    起動の 15 秒後に 1 回知らせ、確認の OK・NG をデプロイ通知のチャンネルへ出す
	//  CONCORDIA_CHECKOUT_DEPLOY=1: Revisor の checkout_published の知らせで、本体クローンの build と Excubitor 経由の再起動をする
	bool deploy_notices = false;
	bool checkout_deploy = false;
	for (const auto& [name, target] : {std::pair<const char*, bool*>{"CONCORDIA_DEPLOY_NOTICES", &deploy_notices},
			 std::pair<const char*, bool*>{"CONCORDIA_CHECKOUT_DEPLOY", &checkout_deploy}}) {
		const auto flag = env.get(name);
		if (flag && *flag != "1" && *flag != "0") {
			std::cerr << "concordia: " << name << " must be 1 or 0\n";
			return 2;
		}
		*target = flag == std::optional<std::string>("1");
	}
	if ((deploy_notices || checkout_deploy) && !kept_db_path) {
		std::cerr << "concordia: CONCORDIA_DEPLOY_NOTICES=1 / CONCORDIA_CHECKOUT_DEPLOY=1 need CONCORDIA_DB_PATH\n";
		return 2;
	}
	std::unique_ptr<notify::DiscordConfigRepository> deploy_config;
	std::unique_ptr<deploy::DeployLedgers> deploy_ledgers;
	std::unique_ptr<deploy::DeployNoticeRuntime> deploy_runtime;
	std::unique_ptr<deploy::NoticeDesk> notice_desk;
	std::unique_ptr<shared::Periodic> self_deployment;
	std::unique_ptr<deploy::CheckoutDeployer> checkout_deployer;
	std::unique_ptr<deploy::CheckoutNoticeWatch> checkout_watch;
	std::unique_ptr<http::SlowLane> checkout_lane;
	const auto checkout_stopping = std::make_shared<std::atomic<bool>>(false);
	if (deploy_notices || checkout_deploy) {
		try {
			auto config_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
			notify::ensure_discord_config_schema(config_db);
			deploy_config = std::make_unique<notify::DiscordConfigRepository>(std::move(config_db));
			auto ledger_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
			deploy::ensure_deploy_ledger_schema(ledger_db);
			deploy_ledgers = std::make_unique<deploy::DeployLedgers>(std::move(ledger_db), shared::now_ms);
		} catch (const std::exception& error) {
			std::cerr << "concordia: database (deploy notices): " << error.what() << "\n";
			return 2;
		}
		deploy::DeployRuntimeOptions deploy_options;
		deploy_options.discord_config = deploy_config.get();
		deploy_options.slack_config = [open_db](const std::string& key) -> std::optional<std::string> {
			auto db = open_db();
			if (!db) return std::nullopt;
			const auto stored = slack::read_slack_config_table(*db);
			const auto it = stored.find(key);
			if (it == stored.end()) return std::nullopt;
			return it->second;
		};
		deploy_options.box = pr_secret_box.get();
		deploy_options.rest = discord_rest.get();
		deploy_options.projects = project_codes.get();
		deploy_options.ledgers = deploy_ledgers.get();
		if (org_store) deploy_options.subsidiaries = [store = org_store.get()](bool include_intake) { return deploy::subsidiary_candidates(*store, include_intake); };
		//子会社の Bot で送るのも、本社の Discord の旗が入っているときだけ
		if (discord_rest) deploy_options.rest_for_token = [api_base = discord_notify->rest.api_base, observe_discord](const std::string& token) { return notify::DiscordRest({api_base, token, observe_discord}); };
		//新しい登録を控える (TS 版と同じ台帳。知らせるのは最初の push のときで、その口はセッションの側なので C++ 版に無い)
		deps.project_code_write.arm_project_notice = [ledgers = deploy_ledgers.get()](const deploy::ProjectCreatedEvent& event) { ledgers->arm_project_notice(event); };
		deploy_options.revisor_base_url = [&revisor_reader] { return revisor_reader.base_url(); };
		deploy_options.log = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		deploy_runtime = std::make_unique<deploy::DeployNoticeRuntime>(std::move(deploy_options));
		if (!discord_rest) std::cerr << "concordia: deploy notices: CONCORDIA_DISCORD_ENABLED is not 1, so channel notices fail (webhooks still work)\n";
	}
	if (deploy_notices) {
		//受けた知らせは裏で配り、送ってきたサービスを 1 秒より長く待たせない。残りがあれば、待ち受けを始めるときに続ける
		notice_desk = std::make_unique<deploy::NoticeDesk>(deploy::NoticeDeskOptions{}, deploy_ledgers.get(), shared::now_ms,
			[runtime = deploy_runtime.get(), log](const std::string& kind, const lapilli::Json& body) { return deploy::run_notice(*runtime, kind, body, log); }, log);
		//Cc 自身の配備 (TS 版 startSelfDeploymentReport)。起動の 15 秒後に 1 回だけ
		auto* runtime = deploy_runtime.get();
		auto done = std::make_shared<std::atomic<bool>>(false);
		self_deployment = std::make_unique<shared::Periodic>("self deployment report", std::chrono::hours(24), std::chrono::milliseconds(15000),
			[runtime, done] {
				if (done->exchange(true)) return;
				const auto head = release::git_process_command(std::chrono::milliseconds(10000))(std::filesystem::current_path().string(),
					{"rev-parse", "--short=12", "HEAD"});
				std::optional<std::string> current;
				if (head.ok) {
					const auto trimmed = lapilli::text::js_trim(head.stdout_text);
					if (!trimmed.empty()) current = trimmed;
				}
				runtime->report_self_deployment(current, deploy::read_package_version((std::filesystem::current_path() / "package.json").string()),
					shared::format_iso_ms(shared::now_ms()));
			},
			[](const std::string& message) { std::cerr << "concordia: self deployment report failed: " << message << "\n"; });
		//確認の OK・NG の結果 (決定 42 の残り)。開始は経過なので出さない
		testing_deps.on_confirm_result = [runtime](const std::string& action, const std::string& service, const std::string& principal,
											 const release::ConfirmActionResult& result) {
			const auto text = deploy::compose_confirm_result_notice(action, service, principal, result.message);
			if (!text) return;
			try {
				runtime->post_deploy_channel(*text);
			} catch (const std::exception& error) {
				std::cerr << "concordia: confirm result notice failed: " << error.what() << "\n";
			}
		};
		std::cerr << "concordia: deploy notices on (/v1/events/service-deployed|release-published|package-updates, self deployment, confirm results)\n";
	}
	if (checkout_deploy) {
		if (!claims_repo) {
			std::cerr << "concordia: CONCORDIA_CHECKOUT_DEPLOY=1 needs the testing claims table\n";
			return 2;
		}
		deploy::CheckoutDeployDeps deployer;
		deployer.resolve_service_code = [service_map](const std::string& repo_name) { return service_map->resolve(repo_name); };
		deployer.workspace_roots = workspace_roots;
		deployer.restart = [&actio_excubitor](const std::string& code) {
			std::cerr << "concordia: checkout deploy: excubitor control service=" << code << " action=restart\n";
			const auto control = actio_excubitor.control(code, excubitor::ServiceAction::restart, excubitor::kCheckoutDeployEntry);
			deploy::RestartResult result;
			result.ok = control.ok;
			result.stderr_text = control.stderr_text;
			if (control.body.is_object()) {
				if (const auto it = control.body.find("exit_code"); it != control.body.end()) result.exit_code = *it;
			}
			return result;
		};
		deployer.work = service_work;
		deployer.claims = claims_repo.get();
		deployer.build = [](const std::string& repo_path) { return release::build_clone(repo_path, release::npm_process_command()); };
		deployer.now_ms = shared::now_ms;
		checkout_deployer = std::make_unique<deploy::CheckoutDeployer>(std::move(deployer));
		checkout_watch = std::make_unique<deploy::CheckoutNoticeWatch>(shared::now_ms);
		checkout_lane = std::make_unique<http::SlowLane>(1, 8);
		auto* watch = checkout_watch.get();
		auto* deployer_ptr = checkout_deployer.get();
		auto* lane_ptr = checkout_lane.get();
		auto* runtime = deploy_runtime.get();
		auto changed = &release_changed;
		const auto record = [runtime](const std::string& line) {
			try {
				if (!runtime->post_system_channel(line)) std::cerr << "concordia: checkout deploy record not posted (discord_config system_channel_id is not set)\n";
			} catch (const std::exception& error) {
				std::cerr << "concordia: checkout deploy record failed: " << error.what() << "\n";
			}
		};
		//待ちは DB に置き、列は「待ちを空にする」だけを積む。列が満ちていれば、先に積んだ物がまとめて片付ける
		const std::function<void()> drain = [queue = deploy_ledgers.get(), deployer_ptr, changed, record, stopping = checkout_stopping] {
			//止めるときは、残りを DB に置いたまま終わる
			while (!stopping->load()) {
				const auto job = queue->start_checkout();
				if (!job) return;
				const auto outcome = deployer_ptr->deploy({job->repository, job->sha});
				//止まる途中。続きは、控えた仕事から次の起動で行う
				if (outcome.kind == "stopped") return;
				queue->finish_checkout(job->id);
				std::cerr << "concordia: checkout deploy " << deploy::deploy_outcome_json(outcome).dump() << "\n";
				if (*changed) (*changed)();
				//サービスの無いリポ・リポ不明はログだけ (TS 版 record.ts)
				if (!deploy::is_quiet_outcome(outcome)) record(deploy::describe_deploy_outcome(outcome));
			}
		};
		revisor_write_deps.on_checkout_published = [watch, lane_ptr, queue = deploy_ledgers.get(), drain](const std::string& text) {
			const auto input = watch->accept(text);
			if (!input) return;
			if (!input->repository) {
				std::cerr << "concordia: checkout deploy skipped (no repository in the notice)\n";
				return;
			}
			queue->queue_checkout(*input->repository, input->sha);
			(void)lane_ptr->post(drain);
		};
		//前の回が残した待ちを続ける。途中だった物はやり直さず、人に確かめてもらう
		(void)lane_ptr->post([queue = deploy_ledgers.get(), drain, record, deployer_ptr, unfinished] {
			//仕事として控えてある物は、続きの結果を出す
			std::set<std::pair<std::string, std::optional<std::string>>> resumed_jobs;
			for (const auto& work : unfinished) {
				const auto resumed = deployer_ptr->resume(work);
				if (!resumed) continue;
				resumed_jobs.emplace(resumed->input.repository.value_or(""), resumed->input.sha);
				if (resumed->outcome.kind == "stopped") return;
				std::cerr << "concordia: checkout deploy (resumed) " << deploy::deploy_outcome_json(resumed->outcome).dump() << "\n";
				record(deploy::describe_deploy_outcome(resumed->outcome));
			}
			for (const auto& job : queue->take_interrupted_checkouts()) {
				if (resumed_jobs.contains({job.repository, job.sha})) continue;
				const auto name = release::repo_name_from_origin(job.repository);
				std::cerr << "concordia: checkout deploy interrupted repository=" << name << "\n";
				//自分の配備は、自分の再起動で終わる (結果は「Cc 自身の配備」の知らせに出る)
				if (lapilli::text::ascii_lower(name) != "concordia") {
					record("checkout 前進 (" + name + "): 配備の途中で Concordia が再起動しました。動いている版を Excubitor で確かめてください。");
				}
			}
			drain();
		});
		std::cerr << "concordia: checkout deploy on (checkout_published → build → Excubitor restart)\n";
	}
	//  /ex-run・/ex-reboot の仕事は TS 版の discordCommandQueue と同じく 1 本の列で順に
	std::unique_ptr<http::SlowLane> ex_lane;
	//Discord の Gateway と slash コマンド (計画の決定 30、P6b)。CONCORDIA_DISCORD_GATEWAY=1 のときだけつなぐ
	std::unique_ptr<notify::InteractionRouter> interactions;
	//保存期間の掃除と DB の手入れ・人ごとの個人データ (計画の決定 47、P7k)。期間の env は旗に関わらず確かめる (TS 版と同じく誤りなら起動しない)
	retention::RetentionPolicy retention_policy;
	try {
		retention_policy = retention::resolve_retention_policy([&env](std::string_view name) { return env.get(std::string(name)); });
	} catch (const retention::RetentionPolicyError& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	std::unique_ptr<app::RetentionRuntime> retention_runtime;
	bool privacy_enabled = false;
	{
		const auto retention_flag = env.get("CONCORDIA_RETENTION");
		const auto privacy_flag = env.get("CONCORDIA_PRIVACY");
		for (const auto& [name, flag] : {std::pair{"CONCORDIA_RETENTION", retention_flag}, std::pair{"CONCORDIA_PRIVACY", privacy_flag}}) {
			if (flag && *flag != "1" && *flag != "0") {
				std::cerr << "concordia: " << name << " must be 1 or 0\n";
				return 2;
			}
		}
		const bool retention_on = retention_flag == std::optional<std::string>("1");
		privacy_enabled = privacy_flag == std::optional<std::string>("1");
		if ((retention_on || privacy_enabled) && !kept_db_path) {
			std::cerr << "concordia: CONCORDIA_RETENTION=1 and CONCORDIA_PRIVACY=1 need CONCORDIA_DB_PATH\n";
			return 2;
		}
		if (retention_on || privacy_enabled) {
			try {
				retention_runtime = std::make_unique<app::RetentionRuntime>(app::RetentionRuntimeDeps{
					.db_path = *kept_db_path, .db_options = kept_db_options, .sweep = retention_on, .policy = retention_policy, .log = log});
			} catch (const std::exception& error) {
				std::cerr << "concordia: database: " << error.what() << "\n";
				return 2;
			}
		}
		if (privacy_enabled) std::cerr << "concordia: privacy endpoints on (/v1/privacy/people, admin token required)\n";
	}
	//Web の画面 (計画の決定 48、P8)。CONCORDIA_WEB_DIST が指す先に index.html が無ければ起動しない
	std::unique_ptr<web::StaticSite> static_site;
	if (const auto web_dist = env.get("CONCORDIA_WEB_DIST"); web_dist && !web_dist->empty()) {
		try {
			static_site = web::StaticSite::open(*web_dist);
		} catch (const std::exception& error) {
			std::cerr << "concordia: CONCORDIA_WEB_DIST: " << error.what() << "\n";
			return 2;
		}
		std::cerr << "concordia: serving the web UI from CONCORDIA_WEB_DIST\n";
	}
	//スプリントの人の判断 (計画の決定 62)。TS 版と同じ台帳とフォーラムに書くので、入れ替え (P10) までは既定で切
	std::unique_ptr<sprints::Ledger> sprint_ledger;
	std::unique_ptr<sprints::Delivery> sprint_delivery;
	std::unique_ptr<shared::Periodic> sprint_tick;
	const auto sprint_stopped = std::make_shared<std::atomic<bool>>(false);
	try {
		deps.sprints.write_enabled = config::read_switch(env, "CONCORDIA_SPRINT_DIALOGUES");
		if (deps.sprints.write_enabled && !kept_db_path) throw std::runtime_error("CONCORDIA_SPRINT_DIALOGUES=1 needs CONCORDIA_DB_PATH");
		if (kept_db_path) {
			auto sprint_db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
			sprints::ensure_schema(sprint_db);
			sprint_ledger = std::make_unique<sprints::Ledger>(std::move(sprint_db), shared::now_ms);
			deps.sprints.ledger = sprint_ledger.get();
		}
		if (deps.sprints.write_enabled && discord_notify && discord_notify->guild_id) {
			const auto origin = lapilli::url::parse(env.get("CONCORDIA_ACTIO_PUBLIC_ORIGIN").value_or(""));
			if (!origin || origin->protocol != "https:" || origin->href() != origin->origin() + "/") {
				throw std::runtime_error("CONCORDIA_SPRINT_DIALOGUES=1 with Discord needs CONCORDIA_ACTIO_PUBLIC_ORIGIN (https://<host>)");
			}
			sprints::DeliveryDeps delivery;
			delivery.ledger = sprint_ledger.get();
			delivery.forum.emplace(std::make_shared<const notify::DiscordRest>(discord_notify->rest), *discord_notify->guild_id);
			delivery.parent_id = [tables = config_tables.get()] {
				const auto id = tables ? tables->snapshot().get(settings::SettingStore::Discord, "meta_category_id") : std::nullopt;
				return id && notify::is_snowflake(*id) ? id : std::nullopt;
			};
			delivery.origin = origin->origin();
			delivery.stopped = [sprint_stopped] { return sprint_stopped->load(); };
			delivery.log = log;
			sprint_delivery = std::make_unique<sprints::Delivery>(std::move(delivery));
			sprint_tick = std::make_unique<shared::Periodic>("sprint dialogues", std::chrono::milliseconds(3000), [d = sprint_delivery.get()] { d->deliver(); }, log, true);
		}
		if (deps.sprints.write_enabled) std::cerr << "concordia: sprint dialogues on (" << (sprint_delivery ? "cards in the Discord forum" : "ledger only, no Discord") << ")\n";
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//バグバウンティ (計画の決定 64)。TS 版と同じ表・チャンネルに書くので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::BountyRuntime> bounty_runtime;
	try {
		const bool enabled = config::read_switch(env, "CONCORDIA_BOUNTY");
		if (enabled && !kept_db_path) throw std::runtime_error("CONCORDIA_BOUNTY=1 needs CONCORDIA_DB_PATH");
		if (kept_db_path) {
			app::BountyRuntimeDeps bounty;
			bounty.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			bounty.enabled = enabled;
			bounty.projects = project_codes.get();
			bounty.org_store = org_store.get();
			bounty.config = config_tables.get();
			bounty.box = pr_secret_box.get();
			bounty.ledger = federation_runtime ? &federation_runtime->ledger() : nullptr;
			bounty.observations = &nexus_observations;
			bounty.site_owners = nexus_owners;
			bounty.pull_requests = pr_records.get();
			bounty.actio.bindings = actio_runtime->binding_reader();
			bounty.actio.request = actio_runtime->request();
			bounty.log = log;
			std::optional<app::BountyDiscordDeps> discord;
			if (enabled && discord_notify && discord_notify->guild_id) {
				discord.emplace();
				discord->rest = std::make_shared<const notify::DiscordRest>(discord_notify->rest);
				discord->guild_id = *discord_notify->guild_id;
				discord->rest_for_token = [api_base = discord_notify->rest.api_base, observe_discord](const std::string& token) { return notify::DiscordRest({api_base, token, observe_discord}); };
				discord->is_authority = [roster = staff_repo.get(), authority = staff::bind_input_authority(staff::read_owner_principal(env))](const std::string& user_id) {
					const auto role = roster ? roster->role_of(staff::Platform::discord, user_id) : std::nullopt;
					return staff::role_at_least(role, staff::StaffRole::manager) ||
						staff::decide_staff_capability(authority, staff::Platform::discord, user_id, staff::StaffCapability::session_control).allowed;
				};
			}
			bounty_runtime = std::make_unique<app::BountyRuntime>(std::move(bounty), std::move(discord));
			deps.bounty = bounty_runtime->routes();
			if (deploy_runtime && enabled) {
				deploy_runtime->set_resolved_reports([runtime = bounty_runtime.get()](const std::string& project, const deploy::ServiceDeployedEvent& event,
														 const std::vector<std::string>& pull_requests) {
					return runtime->resolved_section(project, event.code, event.current_hash, pull_requests);
				});
			}
			if (enabled) std::cerr << "concordia: " << bounty_runtime->describe() << "\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//考える仕事は、環境の Nexus に委託する (spec/feature/delegated-thinking.md、計画の決定 92)。管制は AI を呼ばず、AI の鍵も持たない。既定は切
	std::unique_ptr<app::WorkBudgetRuntime> work_budget;
	std::unique_ptr<app::ThinkingRuntime> thinking_runtime;
	thinking::OffDesk thinking_off;
	try {
		const bool delegated_thinking = config::read_switch(env, "CONCORDIA_DELEGATED_THINKING");
		if (delegated_thinking && !kept_db_path) throw std::runtime_error("CONCORDIA_DELEGATED_THINKING=1 needs CONCORDIA_DB_PATH");
		if (delegated_thinking && !gate_config) throw std::runtime_error("CONCORDIA_DELEGATED_THINKING=1 needs CONCORDIA_WORKER_GATE_URL (workers carry the thinking work to Nexus)");
		//前の旗のまま起こして、黙って AI の機能が止まらないようにする
		if (config::read_switch(env, "CONCORDIA_AI")) throw std::runtime_error("CONCORDIA_AI was removed: Concordia no longer calls AI itself. Remove it and set CONCORDIA_DELEGATED_THINKING=1");
		app::WorkBudgetRuntimeDeps budget;
		budget.enabled = delegated_thinking;
		if (kept_db_path) budget.db = lapilli::sqlite::Database::open(*kept_db_path, kept_db_options);
		for (auto& [role, model] : budget.models) {
			const auto chosen = lapilli::text::js_trim(env.get("CONCORDIA_AI_MODEL_" + lapilli::text::ascii_upper(role)).value_or(""));
			if (!chosen.empty()) model = chosen;
		}
		if (delegated_thinking && discord_notify) {
			budget.notify = [rest = discord_rest.get(), channel = discord_notify->control_channel_id](const std::string& text) { return rest->send_message(channel, text).ok; };
		}
		budget.log = log;
		work_budget = std::make_unique<app::WorkBudgetRuntime>(std::move(budget));
		deps.ai_budget = work_budget->routes();
		if (delegated_thinking) {
			thinking_runtime = std::make_unique<app::ThinkingRuntime>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options), org::Clock{shared::now_ms, shared::random_uuid}, work_budget->budget(), log);
			std::cerr << "concordia: thinking work is delegated to Nexus through the workers (knowledge flow, knowledge search, daily goals, team discussion)\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	thinking::Desk& thinking_desk = thinking_runtime ? static_cast<thinking::Desk&>(thinking_runtime->ledger()) : thinking_off;
	//CLI と MCP が使うクライアントの鍵 (計画の決定 81)
	std::unique_ptr<interfaces::ClientStore> interface_clients;
	std::unique_ptr<shared::Periodic> interface_sweeper;
	try {
		deps.interfaces.enabled = config::read_switch(env, "CONCORDIA_INTERFACES");
		if (deps.interfaces.enabled && !kept_db_path) throw std::runtime_error("CONCORDIA_INTERFACES=1 needs CONCORDIA_DB_PATH");
		if (kept_db_path) {
			interface_clients = std::make_unique<interfaces::ClientStore>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options), org::Clock{shared::now_ms, shared::random_uuid});
			deps.interfaces.store = interface_clients.get();
			deps.interfaces.log = log;
			if (deps.interfaces.enabled) {
				interface_sweeper = std::make_unique<shared::Periodic>("interface call log sweep", std::chrono::hours(1), [store = interface_clients.get()] { store->sweep(); }, log, true);
				interface_sweeper->start();
				std::cerr << "concordia: client tokens for concordia-cli and concordia-mcp on\n";
			}
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//Memoria への要求。CONCORDIA_SERVICE_LINK_MEMORIA=1 なら、サービス間の通信で頼む
	const auto memoria_fetch = [&chain_runtime](const std::string& base) -> chain::HttpFetch {
		chain::HttpFetch http = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
		if (!chain_runtime) return http;
		return chain_runtime->memoria(base, std::move(http));
	};
	//デイリーゴール (計画の決定 71)。TS 版と同じ表・チャンネル・日記に書くので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::DailyGoalRuntime> daily_goals;
	app::DailyGoalRuntime* goal_channel = nullptr;	//投稿とボタンを受けるとき (旗が入) だけ
	try {
		const bool enabled = config::read_switch(env, "CONCORDIA_DAILY_GOALS");
		if (enabled && !(kept_db_path && discord_notify && discord_notify->gateway && discord_notify->guild_id)) {
			throw std::runtime_error("CONCORDIA_DAILY_GOALS=1 needs CONCORDIA_DB_PATH, CONCORDIA_DISCORD_ENABLED=1 and CONCORDIA_DISCORD_GATEWAY=1");
		}
		if (kept_db_path) {
			app::DailyGoalRuntimeDeps goals;
			goals.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			goals.enabled = enabled;
			goals.env = &env;
			goals.config = config_tables.get();
			goals.projects = project_codes.get();
			goals.pull_requests = pr_records.get();
			goals.revisor = revisor_reader.reader();
			goals.actio = actio_runtime.get();
			goals.staff = staff_repo.get();
			goals.desk = &thinking_desk;
			goals.memoria_url = env.get("CONCORDIA_MEMORIA_URL").value_or("http://127.0.0.1:5180");
			goals.fetch = memoria_fetch(goals.memoria_url);
			goals.log = log;
			std::optional<app::DailyGoalDiscordDeps> discord;
			if (enabled) discord = {std::make_shared<const notify::DiscordRest>(discord_notify->rest), *discord_notify->guild_id};
			daily_goals = std::make_unique<app::DailyGoalRuntime>(std::move(goals), std::move(discord));
			deps.daily_goals = daily_goals->routes();
			if (enabled) {
				goal_channel = daily_goals.get();
				std::cerr << "concordia: " << daily_goals->describe() << "\n";
			}
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//チームの議論のまとめと自動の返事 (計画の決定 71)。TS 版の Bot と同じ表・チャンネルに書くので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::DiscussionRuntime> discussion_runtime;
	try {
		app::DiscussionRuntimeDeps discussion;
		discussion.facilitate = config::read_switch(env, "CONCORDIA_TEAM_DISCUSSION");
		discussion.reply = config::read_switch(env, "CONCORDIA_TEAM_DISCUSSION_REPLY");
		discussion.notion_token = config::take_secret_env(discussion::kNotionTokenEnv);
		const bool guild_ready = discord_notify && discord_notify->guild_id;
		if ((discussion.facilitate || discussion.reply) && (!org_store || !discord_config || !guild_ready)) {
			throw std::runtime_error("CONCORDIA_TEAM_DISCUSSION=1 and CONCORDIA_TEAM_DISCUSSION_REPLY=1 need CONCORDIA_MODE=org, CONCORDIA_DB_PATH, CONCORDIA_DISCORD_ENABLED=1 and CONCORDIA_DISCORD_GATEWAY=1");
		}
		if (org_store) {
			discussion.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			if (guild_ready) discussion.guild = std::make_shared<const teams::Guild>(std::make_shared<const notify::DiscordRest>(discord_notify->rest), *discord_notify->guild_id);
			discussion.desk = &thinking_desk;
			discussion.config = [repo = discord_config.get()](const std::string& key) { return repo->get(key); };
			discussion.fetch = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
			discussion.log = log;
			discussion_runtime = std::make_unique<app::DiscussionRuntime>(std::move(discussion));
			deps.discussion = discussion_runtime->routes();
			if (discussion_runtime->active()) std::cerr << "concordia: " << discussion_runtime->describe() << "\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//ナレッジフローとナレッジ検索 (計画の決定 71)。TS 版の Bot と同じ表・チャンネルに書くので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::KnowledgeRuntime> knowledge_runtime;
	try {
		app::KnowledgeRuntimeDeps knowledge;
		knowledge.flow = config::read_switch(env, "CONCORDIA_KNOWLEDGE_FLOW");
		knowledge.search = config::read_switch(env, "CONCORDIA_KNOWLEDGE_SEARCH");
		knowledge.notion_token = config::take_secret_env(knowledge::kNotionTokenEnv);
		if ((knowledge.flow || knowledge.search) && (!kept_db_path || !actio_runtime)) throw std::runtime_error("CONCORDIA_KNOWLEDGE_FLOW=1 and CONCORDIA_KNOWLEDGE_SEARCH=1 need CONCORDIA_DB_PATH");
		if (knowledge.search && !(slack_runtime && slack_runtime->config().socket_mode)) {
			throw std::runtime_error("CONCORDIA_KNOWLEDGE_SEARCH=1 needs CONCORDIA_SLACK_ENABLED=1 and CONCORDIA_SLACK_SOCKET_MODE=1");
		}
		if (kept_db_path) {
			knowledge.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			if (discord_notify && discord_notify->gateway && discord_notify->guild_id) {
				knowledge.discord = std::make_shared<const notify::DiscordRest>(discord_notify->rest);
				knowledge.guild_id = *discord_notify->guild_id;
			}
			knowledge.slack = slack_runtime.get();
			for (const auto& scope : lapilli::text::split(env.get("CC_KNOWLEDGE_SLACK_SCOPES").value_or(""), ',')) {
				if (auto name = lapilli::text::js_trim(scope); !name.empty()) knowledge.slack_scopes.insert(std::move(name));
			}
			knowledge.allowed = [authority = staff::bind_input_authority(staff::read_owner_principal(env))](staff::Platform platform, const std::string& user_id, staff::StaffCapability capability) {
				return staff::decide_staff_capability(authority, platform, user_id, capability).allowed;
			};
			knowledge.desk = &thinking_desk;
			knowledge.actio = actio_runtime.get();
			knowledge.projects = project_codes.get();
			knowledge.ledger = federation_runtime ? &federation_runtime->ledger() : nullptr;
			knowledge.trial_project = env.get("CONCORDIA_KNOWLEDGE_TRIAL_PROJECT").value_or("Cc");
			knowledge.memoria_url = env.get("CONCORDIA_MEMORIA_URL").value_or("http://127.0.0.1:5180");
			knowledge.fetch = memoria_fetch(knowledge.memoria_url);
			knowledge.log = log;
			const bool wanted = knowledge.flow || knowledge.search;
			try {
				knowledge_runtime = std::make_unique<app::KnowledgeRuntime>(std::move(knowledge));
				deps.knowledge = knowledge_runtime->routes();
				if (wanted) std::cerr << "concordia: " << knowledge_runtime->describe() << "\n";
			} catch (const std::exception& error) {
				//切のときは、表の形が古くても起動は止めない (口は 503 になる)
				if (wanted) throw;
				std::cerr << "concordia: knowledge flow tables are unavailable: " << error.what() << "\n";
			}
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//起動の提案・本人の入口・朝のまとめ (計画の決定 70)。TS 版と同じ表・管制チャンネルに書くので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::ProposalRuntime> proposal_runtime;
	//起動の途中でやめるときも、委託を受ける口を窓口より先に止める
	const std::shared_ptr<void> stop_chain_first(nullptr, [&chain_runtime](void*) {
		if (chain_runtime) chain_runtime->stop();
	});
	try {
		const bool enabled = config::read_switch(env, "CONCORDIA_LAUNCH_PROPOSALS");
		if (enabled && !kept_db_path) throw std::runtime_error("CONCORDIA_LAUNCH_PROPOSALS=1 needs CONCORDIA_DB_PATH");
		//ほかのサービスからの委託は、持ち主の承認を待つ提案になる
		auto* service_delegations = chain_runtime ? chain_runtime->delegations() : nullptr;
		if (service_delegations != nullptr && !(enabled && federation_runtime)) {
			throw std::runtime_error("CONCORDIA_SERVICE_LINK_DELEGATION=1 needs CONCORDIA_LAUNCH_PROPOSALS=1 and CONCORDIA_FEDERATION_LISTEN=1");
		}
		if (kept_db_path) {
			app::ProposalRuntimeDeps proposal;
			proposal.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			proposal.enabled = enabled;
			proposal.projects = project_codes.get();
			proposal.cards = card_repo.get();
			proposal.config = config_tables.get();
			proposal.ledger = federation_runtime ? &federation_runtime->ledger() : nullptr;
			proposal.actio = actio_runtime.get();
			proposal.widget_token = config::take_secret_env("CONCORDIA_WIDGET_CALLER_TOKEN");
			proposal.remote_token = config::take_secret_env("CONCORDIA_REMOTE_CALLER_TOKEN");
			proposal.control_url = (sso_config ? "https://" + sso_config->public_host : "http://" + host + ":" + std::to_string(port)) + "/control";
			if (enabled && discord_notify) {
				proposal.post_control = [rest = discord_rest.get(), channel = discord_notify->control_channel_id](const std::string& text) { return rest->send_message(channel, text).ok; };
			}
			proposal.log = log;
			proposal.service_delegations = service_delegations != nullptr;
			proposal_runtime = std::make_unique<app::ProposalRuntime>(std::move(proposal));
			if (service_delegations != nullptr) {
				proposal_runtime->observe_delegations([service_delegations](const delegation::Delegation& item) { service_delegations->changed(item); });
				service_delegations->attach(*proposal_runtime->delegations());
			}
			deps.proposals = proposal_runtime->routes();
			deps.owner_entry = proposal_runtime->owner_entry();
			deps.desk.has_proposal = [runtime = proposal_runtime.get()](const std::string& source_key) { return runtime->has_proposal(source_key); };
			if (enabled) std::cerr << "concordia: " << proposal_runtime->describe() << "\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//リアクション操作 (計画の決定 71)。TS 版の Bot と同じリアクションに答えるので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::ReactionRuntime> reaction_runtime;
	try {
		const bool enabled = config::read_switch(env, "CONCORDIA_REACTIONS");
		if (enabled && !(kept_db_path && config_tables && project_codes)) throw std::runtime_error("CONCORDIA_REACTIONS=1 needs CONCORDIA_DB_PATH and the settings key");
		if (kept_db_path && config_tables && project_codes) {
			app::ReactionRuntimeDeps reaction;
			reaction.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			reaction.enabled = enabled;
			reaction.config = config_tables.get();
			reaction.env = &env;
			reaction.workspace_root = [workspace_roots] {
				const auto roots = workspace_roots();
				return roots.empty() ? std::string() : roots.front();
			};
			reaction.catalog = &skill_catalog;
			reaction.projects = project_codes.get();
			reaction.ledger = federation_runtime ? &federation_runtime->ledger() : nullptr;
			reaction.local_prs = [&revisor_reader] { return revisor_reader.list_local_prs(); };
			reaction.staff = staff_repo.get();
			reaction.allowed = [authority = staff::bind_input_authority(staff::read_owner_principal(env))](const std::string& user_id, staff::StaffCapability capability) {
				return staff::decide_staff_capability(authority, staff::Platform::discord, user_id, capability).allowed;
			};
			if (discord_notify && discord_notify->gateway && discord_notify->guild_id) {
				reaction.guild.emplace(std::make_shared<const notify::DiscordRest>(discord_notify->rest), *discord_notify->guild_id);
			}
			reaction.log = log;
			reaction_runtime = std::make_unique<app::ReactionRuntime>(std::move(reaction));
			deps.reactions = reaction_runtime->routes();
			if (enabled) std::cerr << "concordia: reaction workflows on (runs go to the federation task ledger" << (reaction_runtime->listening() ? "" : "; no Discord gateway, settings only") << ")\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//Director (計画の決定 71)。状態の記録と判定だけ。TS 版の巡回と同じ案件を見るので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::DirectorRuntime> director_runtime;
	try {
		const bool enabled = config::read_switch(env, "CONCORDIA_DIRECTOR");
		if (enabled && !kept_db_path) throw std::runtime_error("CONCORDIA_DIRECTOR=1 needs CONCORDIA_DB_PATH");
		if (kept_db_path) {
			app::DirectorRuntimeDeps director;
			director.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			director.enabled = enabled;
			director.config = config_tables.get();
			director.env = &env;
			if (federation_runtime) director.ledger_task = [ledger = &federation_runtime->ledger()](const std::string& id) { return ledger->get(id); };
			if (discord_notify) {
				auto rest = std::make_shared<const notify::DiscordRest>(discord_notify->rest);
				if (discord_notify->guild_id) director.guild.emplace(rest, *discord_notify->guild_id);
				director.notify = [rest, channel = discord_notify->control_channel_id](const std::string& text) { return rest->send_message(channel, text).ok; };
			}
			director.clock = {shared::now_ms, shared::random_uuid};
			director.log = log;
			director_runtime = std::make_unique<app::DirectorRuntime>(std::move(director));
			deps.director = director_runtime->routes();
			if (enabled) std::cerr << "concordia: director state checks on (records and judgements only; no sessions are started)\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//定時ジョブ (計画の決定 71)。TS 版の cron と同じ時刻に動くので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::CronRuntime> cron_runtime;
	try {
		const bool enabled = config::read_switch(env, "CONCORDIA_CRON_AGENTS");
		if (enabled && !(kept_db_path && config_tables && config_tables->can_encrypt())) throw std::runtime_error("CONCORDIA_CRON_AGENTS=1 needs CONCORDIA_DB_PATH and the settings key");
		if (!instructions_enabled && kept_db_path && config_tables) {
			app::CronRuntimeDeps cron_deps;
			cron_deps.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			cron_deps.enabled = enabled;
			cron_deps.config = config_tables.get();
			cron_deps.env = &env;
			const auto root = [workspace_roots] {
				const auto roots = workspace_roots();
				if (roots.empty()) throw std::runtime_error("no workspace root is configured");
				return roots.front();
			};
			cron_deps.sources.services = [client = status_client.get()] {
				if (!client) throw std::runtime_error("service status is not available");
				return client->get();
			};
			cron_deps.sources.review_targets = [root] { return cron::read_review_targets(root(), cron::read_service_map(root()), cron::git_read); };
			cron_deps.sources.articles = [root] { return cron::read_articles(root()); };
			cron_deps.sources.dependency_repos = [root, tables = config_tables.get(), &env] {
				return cron::read_dependency_repos(root(), cron::read_service_map(root()), admin::AdminSettings(tables->snapshot(), env).github_org(), cron::git_read);
			};
			cron_deps.sources.project_codes = [projects = project_codes.get()] {
				std::vector<std::string> codes;
				if (projects) {
					for (const auto& row : projects->list()) codes.push_back(row.code);
				}
				return codes;
			};
			cron_deps.sweep_mail = [url = excubitor_base] {
				const excubitor::ExcubitorClient client(url);
				return cron::sweep_mail([&client] { return excubitor::resolve_service_port(client.find_service("quaestor", 5000)); }, [](const lapilli::http::ClientRequest& r) { return lapilli::http::fetch(r); });
			};
			cron_deps.cards = card_repo.get();
			if (proposal_runtime && deps.proposals.write_enabled) cron_deps.propose = [runtime = proposal_runtime.get()](const proposals::Draft& draft) { runtime->propose(draft); };
			if (discord_notify) {
				cron_deps.post = [rest = std::make_shared<const notify::DiscordRest>(discord_notify->rest), channel = discord_notify->control_channel_id](const std::string& text) { return rest->send_message(channel, text).ok; };
			}
			cron_deps.now = shared::now_ms;
			cron_deps.random = [] { return lapilli::crypto::random_hex(3); };
			cron_deps.log = log;
			cron_runtime = std::make_unique<app::CronRuntime>(std::move(cron_deps));
			deps.cron_jobs = cron_runtime->routes();
			if (enabled) std::cerr << "concordia: cron jobs on (external agents only; jobs without an agent do not run)\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//閉じたチャンネル (個人相談・報告用。計画の決定 65)。TS 版の Bot と同じ表・カテゴリ・コマンドを使うので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::PrivateRooms> private_rooms;
	try {
		if (config::read_switch(env, "CONCORDIA_PRIVATE_ROOMS")) {
			if (!kept_db_path || !staff_repo || !discord_notify || !discord_notify->guild_id) {
				throw std::runtime_error("CONCORDIA_PRIVATE_ROOMS=1 needs CONCORDIA_DB_PATH, CONCORDIA_DISCORD_ENABLED=1 and CONCORDIA_DISCORD_GATEWAY=1");
			}
			app::PrivateRoomsDeps rooms;
			rooms.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			rooms.guild = std::make_shared<const teams::Guild>(std::make_shared<const notify::DiscordRest>(discord_notify->rest), *discord_notify->guild_id);
			rooms.clock = {shared::now_ms, shared::random_uuid};
			rooms.roster = [staff = staff_repo.get(), org = org_store.get()] {
				const auto role = private_rooms::hideout_approver_role(org ? org::list_departments(*org, {}) : std::vector<lapilli::json::Json>{});
				std::vector<std::string> out;
				for (const auto& member : staff->list(staff::Platform::discord)) {
					if (staff::role_at_least(member.role, role == "executive" ? staff::StaffRole::executive : staff::StaffRole::manager)) out.push_back(member.platform_user_id);
				}
				return out;
			};
			rooms.default_viewer = [tables = config_tables.get(), &env]() -> std::optional<std::string> {
				if (!tables) return std::nullopt;
				const auto stored = tables->snapshot();
				return admin::AdminSettings(stored, env).mention_user_id();
			};
			rooms.log = log;
			private_rooms = std::make_unique<app::PrivateRooms>(std::move(rooms));
			deps.private_channels = private_rooms->routes();
			std::cerr << "concordia: private rooms on (/hideout and report channels)\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//CDGD のマネジメント (計画の決定 63)。TS 版と同じ表・チャンネルに書くので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::ManagementRuntime> management_runtime;
	try {
		deps.management.write_enabled = config::read_switch(env, "CONCORDIA_MANAGEMENT");
		if (deps.management.write_enabled && !kept_db_path) throw std::runtime_error("CONCORDIA_MANAGEMENT=1 needs CONCORDIA_DB_PATH");
		if (kept_db_path) {
			app::ManagementRuntimeDeps management;
			management.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			management.enabled = deps.management.write_enabled;
			management.ledger = federation_runtime ? &federation_runtime->ledger() : nullptr;
			management.org_store = org_store.get();
			management.cards = card_repo.get();
			management.web_url = [base = sso_config ? "https://" + sso_config->public_host : "http://" + host + ":" + std::to_string(port)](const std::string& path) { return base + path; };
			management.env = [&env](const char* name) { return env.get(name); };
			management.log = log;
			std::optional<app::ManagementDiscordDeps> discord;
			if (management.enabled && discord_notify && discord_notify->guild_id) {
				discord.emplace();
				discord->rest = std::make_shared<const notify::DiscordRest>(discord_notify->rest);
				discord->guild_id = *discord_notify->guild_id;
				discord->control_channel_id = discord_notify->control_channel_id;
				discord->allowed = [authority = staff::bind_input_authority(staff::read_owner_principal(env))](const std::string& user_id) {
					return staff::decide_staff_capability(authority, staff::Platform::discord, user_id, staff::StaffCapability::session_control).allowed;
				};
			}
			management_runtime = std::make_unique<app::ManagementRuntime>(std::move(management), std::move(discord));
			deps.management.service = &management_runtime->service();
			if (deps.management.write_enabled) std::cerr << "concordia: " << management_runtime->describe() << "\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//GitHub の Issue から作業を始める流れ (計画の P9-16)。TS 版と同じ表に書き、同じ Issue へコメントするので、入れ替え (P10) までは既定で切
	std::unique_ptr<app::GithubIssueRuntime> issue_runs;
	try {
		const bool enabled = config::read_switch(env, "CONCORDIA_GITHUB_ISSUE_RUNS");
		if (enabled && (!kept_db_path || !federation_runtime)) throw std::runtime_error("CONCORDIA_GITHUB_ISSUE_RUNS=1 needs CONCORDIA_DB_PATH and CONCORDIA_FEDERATION_LISTEN=1");
		if (kept_db_path) {
			app::GithubIssueRuntimeDeps issues;
			issues.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			issues.enabled = enabled;
			issues.config = config_tables.get();
			issues.env = &env;
			issues.projects = project_codes.get();
			issues.ledger = federation_runtime ? &federation_runtime->ledger() : nullptr;
			issues.cards = card_repo.get();
			issues.local_prs = [&revisor_writer] { return revisor_writer.list_local_pull_requests(std::nullopt); };
			issues.find_revisor = [find_revisor] { return find_revisor("revisor"); };
			issues.gh = pr::gh_cli_runner();
			issues.exec = github_issues::process_exec();
			issues.body_dir = (std::filesystem::current_path() / "github-issues").string();
			issues.settings_url = (sso_config ? "https://" + sso_config->public_host : "http://" + host + ":" + std::to_string(port)) + "/settings";
			issues.log = log;
			issue_runs = std::make_unique<app::GithubIssueRuntime>(std::move(issues));
			deps.github = issue_runs->routes();
			if (enabled) std::cerr << "concordia: " << issue_runs->describe() << "\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//各自の Nexus の設定を、持ち主が認める所 (計画の決定 90)。オートループより先に作る
	std::unique_ptr<app::NexusSettingsRuntime> nexus_settings;
	try {
		app::NexusSettingsRuntimeDeps settings;
		if (kept_db_path) settings.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
		settings.enabled = config::read_switch(env, "CONCORDIA_NEXUS_SETTINGS");
		settings.sso = sso_config.has_value();
		settings.cards = card_repo.get();
		settings.log = log;
		nexus_settings = std::make_unique<app::NexusSettingsRuntime>(std::move(settings));
		nexus_settings->connect(deps);
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//各自の Nexus が回すオートループの状態 (計画の決定 87)。受けるのは旗が入のときだけ
	std::unique_ptr<app::AutoLoopRuntime> auto_loop_runtime;
	try {
		app::AutoLoopRuntimeDeps loop;
		if (kept_db_path) loop.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
		loop.enabled = config::read_switch(env, "CONCORDIA_NEXUS_LOOP");
		loop.settings_approved = nexus_settings->loop_approved();
		loop.config = config_tables.get();
		loop.projects = project_codes.get();
		loop.discord = discord_rest.get();
		loop.log = log;
		loop.clock = {shared::now_ms, shared::random_uuid};
		auto_loop_runtime = std::make_unique<app::AutoLoopRuntime>(std::move(loop));
		auto_loop_runtime->connect(deps);
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//クラウドのセッションで 1 回だけ動かす台帳 (spec/feature/session-runs.md)。Cc からは起動しない。既定は切
	std::unique_ptr<app::SessionRunRuntime> session_run_runtime;
	std::unique_ptr<app::StateMirrorRuntime> state_mirror_runtime;	//子が見た状態の写し。既定は切
	std::unique_ptr<review_relay::Ledger> review_ledger;	//離れた所の Revisor への審査の頼み。既定は切
	std::unique_ptr<worker_gate::Runtime> gate_runtime;	//公開の 443 から来るワーカーを受ける (spec/feature/worker-gate.md)。台帳より先に止める
	try {
		if (auto runs = app::read_session_run_config(env, [&env](std::string_view name) { return env.take(name); }, kept_db_path)) {
			session_run_runtime = std::make_unique<app::SessionRunRuntime>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options), std::move(*runs),
				org::Clock{shared::now_ms, shared::random_uuid}, log);
			session_run_runtime->connect(deps);
		}
		state_mirror_runtime = app::StateMirrorRuntime::open(env, shared::now_ms);
		std::function<session_runs::CallAnswer(const std::string&, const std::string&)> take_state;
		if (state_mirror_runtime) take_state = [mirror = state_mirror_runtime.get()](const std::string& worker, const std::string& body) { return mirror->take(worker, body); };
		//ワーカー用 Cc からの取り次ぎを、台帳と拠点の登録につなぐ
		if (auto* relay = chain_runtime ? chain_runtime->run_relay() : nullptr) {
			if (!session_run_runtime || deps.nexus.sites == nullptr) throw std::runtime_error("CONCORDIA_WORKER_LISTEN needs CONCORDIA_SESSION_RUNS=1 and CONCORDIA_FEDERATION_LISTEN=1");
			relay->attach({.ledger = &session_run_runtime->ledger(), .sites = deps.nexus.sites, .state = take_state});
			deps.session_runs.workers = [relay] { return relay->workers(); };
			std::cerr << "concordia: takes session run relays from workers on port " << chain_runtime->worker_port() << "\n";
		}
		if (state_mirror_runtime) deps.review_orders.states = [mirror = state_mirror_runtime.get()] { return mirror->mirror().view(); };
		std::function<session_runs::CallAnswer(const std::string&, const std::string&)> take_review;
		if (config::read_switch(env, "CONCORDIA_REVIEW_RELAY")) {
			if (!gate_config || !kept_db_path) throw std::runtime_error("CONCORDIA_REVIEW_RELAY=1 needs CONCORDIA_WORKER_GATE_URL and CONCORDIA_DB_PATH");
			//頼める相手は、審査を任せるトークンを持つワーカーだけ。gate_runtime は、口より先に作り終わる
			review_ledger = std::make_unique<review_relay::Ledger>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options),
				review_relay::Ledger::Options{.clock = {shared::now_ms, shared::random_uuid}, .trusted = [&gate_runtime](const std::string& worker) { return gate_runtime && gate_runtime->tokens().reviews(worker); }, .log = log});
			deps.review_orders.ledger = review_ledger.get();
			take_review = [ledger = review_ledger.get()](const std::string& worker, const std::string& body) {
				auto answer = ledger->answer(worker, body);
				return session_runs::CallAnswer{answer.status, std::move(answer.body)};
			};
		}
		std::function<session_runs::CallAnswer(const std::string&, const std::string&)> take_thinking;
		if (thinking_runtime) take_thinking = [thinking = thinking_runtime.get()](const std::string& worker, const std::string& body) { return thinking->carry(worker, body); };
		if (gate_config) {
			if (!session_run_runtime || deps.nexus.sites == nullptr) throw std::runtime_error("CONCORDIA_WORKER_GATE_URL needs CONCORDIA_SESSION_RUNS=1 and CONCORDIA_FEDERATION_LISTEN=1");
			gate_runtime = std::make_unique<worker_gate::Runtime>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options), *gate_config,
				worker_gate::Runtime::Parts{.ledger = &session_run_runtime->ledger(), .sites = deps.nexus.sites, .state = take_state, .think = take_thinking,
					.loop = [loop = http::LoopCallDeps{deps.auto_loop, deps.nexus_settings, deps.nexus}](const std::string& site, const std::string& body) { return http::answer_loop_call(loop, site, body); },
					.review = take_review,
					.others = std::move(tailnet_workers), .now_ms = shared::now_ms, .log = log});
			deps.worker_tokens = worker_gate::token_routes(*gate_runtime);
			deps.worker_tokens.local_enrollment = config::read_switch(env, "CONCORDIA_LOCAL_WORKER_ENROLLMENT");
			if (thinking_runtime) thinking_runtime->serve([gate = gate_runtime.get()] { return gate->tokens().view(); });
			deps.session_runs.workers = [gate = gate_runtime.get(), others = deps.session_runs.workers] {
				auto out = others ? others() : lapilli::Json::array();
				for (auto& worker : gate->gate().workers()) out.push_back(std::move(worker));
				return out;
			};
			std::cerr << "concordia: takes workers from " << gate_config->url.base << " on 127.0.0.1:" << gate_config->port << " (put the TLS entrance in front of it)\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	//ワークフローのループの見える化 (計画の決定 89)。読むだけで、書くのは自分の表 loop_steps だけ。旗が切なら表も作らない
	std::unique_ptr<app::LoopsRuntime> loops_runtime;
	//Revisor の PR の一覧は、ループの見える化と出来事の一覧が同じ読み取りを使う
	constexpr std::int64_t kReviewShareMs = 30'000;
	const auto review_cache = std::make_shared<pr::SharedReadCache<std::vector<pr::LocalPr>>>(kReviewShareMs, shared::now_ms);
	const auto shared_reviews = [&revisor_reader, review_cache] { return review_cache->get("all", [&revisor_reader] { return revisor_reader.list_local_prs(); }); };
	try {
		if (config::read_switch(env, "CONCORDIA_LOOPS")) {
			app::LoopsRuntimeDeps view;
			if (kept_db_path) view.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			view.config = config_tables.get();
			view.reviews = shared_reviews;
			view.now_ms = shared::now_ms;
			view.log = log;
			loops_runtime = std::make_unique<app::LoopsRuntime>(std::move(view));
			loops_runtime->connect(deps);
			*local_pr_changed = [before = *local_pr_changed, loops = loops_runtime.get()] {
				if (before) before();
				loops->review_changed();
			};
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: loops: " << error.what() << "\n";
		return 2;
	}
	//出来事の一覧 (spec/feature/event-feed.md)。読むだけで、書くのは自分の表だけ。旗が切なら表も作らない。Hub・拠点・稼働の表・ループを組み終えた後に作る
	std::unique_ptr<app::EventFeedRuntime> event_feed_runtime;
	try {
		if (const auto feed_options = app::read_event_feed_options(env)) {
			using event_feed::Origin;
			app::EventFeedRuntimeDeps feed;
			if (kept_db_path) feed.open_db = [path = *kept_db_path, options = kept_db_options] { return lapilli::sqlite::Database::open(path, options); };
			feed.options = *feed_options;
			feed.reviews = shared_reviews;
			for (const auto& [origin, on] : {std::pair{Origin::cards, card_repo != nullptr}, std::pair{Origin::loops, loops_runtime != nullptr}, std::pair{Origin::hooks, deps.hook_log.enabled},
					 std::pair{Origin::cloud, session_run_runtime != nullptr}, std::pair{Origin::github, pr_reconcile_config.enabled || pr_full_sync_config.enabled}}) {
				if (on) feed.followed.insert(origin);
			}
			feed.now_ms = shared::now_ms;
			feed.log = log;
			event_feed_runtime = std::make_unique<app::EventFeedRuntime>(std::move(feed));
			event_feed_runtime->connect(deps);
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: event feed: " << error.what() << "\n";
		return 2;
	}
	if (loops_runtime || event_feed_runtime) {
		*local_pr_changed = [before = *local_pr_changed, review_cache, feed = event_feed_runtime.get()] {
			review_cache->invalidate();	//知らせの後は、前の写しで答えない
			if (before) before();
			if (feed != nullptr) feed->review_changed();
		};
	}
	//Discord の配達の点検 (計画の P9-16)。読む口は旗によらず動き、報告チャンネルへの知らせは CONCORDIA_RELAY_HEALTH=1 のときだけ
	std::unique_ptr<app::RelayHealth> delivery_health;
	try {
		const bool notices = config::read_switch(env, "CONCORDIA_RELAY_HEALTH");
		if (notices && (!kept_db_path || !discord_rest)) throw std::runtime_error("CONCORDIA_RELAY_HEALTH=1 needs CONCORDIA_DB_PATH and CONCORDIA_DISCORD_ENABLED=1");
		app::RelayHealthDeps health{discord_sends, nullptr, {}, shared::now_ms, log};
		if (kept_db_path) {
			using relay_health::Feature;
			std::set<Feature> active;
			if (sprint_delivery) active.insert(Feature::sprints);
			if (goal_channel) active.insert(Feature::daily_goals);
			if (discussion_runtime && discussion_runtime->active()) active.insert(Feature::discussion);
			if (bounty_runtime && bounty_runtime->discord_deps()) active.insert(Feature::bounty);
			if (management_runtime && management_runtime->discord_cards()) active.insert(Feature::management);
			if (test_forum_sync) active.insert(Feature::review_reports);
			if (private_rooms) active.insert(Feature::private_rooms);
			if (knowledge_runtime && knowledge_runtime->on_discord()) active.insert(Feature::knowledge);
			health.ledgers = std::make_unique<relay_health::Ledgers>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options), std::move(active));
		}
		if (notices) {
			health.post = [rest = discord_rest.get(), tables = config_tables.get()](const std::string& text) {
				const auto channel = tables->snapshot().get(settings::SettingStore::Discord, "houkoku_channel_id");
				return channel && rest->send_message(*channel, text).ok;
			};
			std::cerr << "concordia: relay health on (stalled Discord deliveries go to the report channel)\n";
		}
		delivery_health = std::make_unique<app::RelayHealth>(std::move(health));
		deps.relay_health.snapshot = [runtime = delivery_health.get()] { return runtime->snapshot(); };
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	std::unique_ptr<http::SlowLane> interaction_lane;
	std::unique_ptr<http::SlowLane> team_lane;	//チームのコマンドの仕事
	//Gateway は管理の口 (/v1/admin/discord/{start|stop|restart}) で止めて繋ぎ直せる (計画の決定 53)。繋ぐたびに新しい物を作る
	struct CurrentGateway {
		std::mutex mutex;
		notify::DiscordGateway* gateway = nullptr;
	};
	const auto current_gateway = std::make_shared<CurrentGateway>();
	app::BotSwitch::Open open_gateway;
	if (discord_notify && discord_notify->gateway) {
		const auto warn = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		const auto read_projects = notify::project_rows_reader(project_codes.get());
		const auto authority = staff::bind_input_authority(staff::read_owner_principal(env));
		const std::function<bool(const std::string&)> is_owner = [authority](const std::string& user_id) {
			return staff::decide_staff_capability(authority, staff::Platform::discord, user_id, staff::StaffCapability::kill_switch).allowed;
		};
		std::optional<notify::ProjectCodeAddPorts> add_project;
		if (project_codes_write) {
			add_project.emplace();
			add_project->allowed = is_owner;
			add_project->add = [write = deps.project_code_write](const lapilli::Json& body) {
				const auto answer = http::register_project_code(write, body);
				return notify::LocalCall{answer.status, lapilli::json::parse(answer.body)};
			};
		}
		std::vector<notify::SlashCommand> commands{notify::budget_command(), notify::stat_command(read_stat),
			notify::projects_command(read_projects), notify::project_code_command(read_projects, std::move(add_project)), notify::prs_command(pr_local_get),
			notify::rv_prs_command(pr_local_get)};
		//持ち主だけが Excubitor のサービスを起動・再起動できる (TS 版の kill_switch の門)
		ex_lane = std::make_unique<http::SlowLane>(1, 8);
		notify::ExCommandPorts ex_ports;
		ex_ports.projects = [&actio_excubitor] {
			const auto response = actio_excubitor.send("GET", "/api/v1/projects", std::nullopt, "discord-command", 5000);
			const auto body = response.body.empty() ? lapilli::Json::object() : lapilli::json::parse(response.body);
			if (response.status < 200 || response.status > 299) {
				const auto error = body.is_object() && body.contains("error") && body.at("error").is_string() ? body.at("error").get<std::string>()
																											  : "HTTP " + std::to_string(response.status);
				throw std::runtime_error(error);
			}
			return excubitor::parse_projects(body);
		};
		ex_ports.control = [&actio_excubitor](const std::string& code, excubitor::ServiceAction action) {
			try {
				const auto response = actio_excubitor.send("POST", "/api/v1/services/" + lapilli::url::encode_uri_component(code) + "/control",
					lapilli::Json{{"action", excubitor::service_action_name(action)}},
					action == excubitor::ServiceAction::restart ? excubitor::kExRebootEntry : excubitor::kExRunEntry, excubitor::kControlTimeoutMs);
				return notify::parse_ex_control(response.status, response.body);
			} catch (const std::exception& error) {
				notify::ExControlResult failed;
				failed.error = error.what();
				return failed;
			}
		};
		ex_ports.work = service_work;
		ex_ports.allowed = is_owner;
		ex_ports.post = [lane = ex_lane.get()](std::function<void()> job) { return lane->post(std::move(job)); };
		ex_ports.log = warn;
		for (const auto& work : unfinished) {
			(void)ex_lane->post([ex_ports, work, tell_resumed] {
				const auto resumed = notify::resume_ex(ex_ports, work);
				if (resumed && !resumed->text.empty()) tell_resumed(resumed->channel_id, resumed->text);
			});
		}
		commands.push_back(notify::ex_run_command(ex_ports));
		commands.push_back(notify::ex_reboot_command(ex_ports));
		//TestWorkflow が有効なときだけ /confirm を出す (TS 版の COMMAND_WORKFLOWS と同じ)
		if (test_workflow && confirm_service && release_lane) {
			notify::ConfirmCommandPorts confirm_ports;
			const auto* testing = &testing_deps;
			confirm_ports.list = [testing] {
				const auto answer = http::confirm_list_local(*testing);
				return notify::LocalCall{answer.status, answer.body};
			};
			confirm_ports.action = [testing](const std::string& action, const lapilli::Json& body) {
				//Discord の利用者 ID は Gateway が確かめている
				const auto answer = http::confirm_action_local(*testing, action, body, body.at("session_id").get<std::string>());
				return notify::LocalCall{answer.status, answer.body};
			};
			//ok は main への反映なので、押せる人はマージのボタンと同じ (社員名簿の管理職以上と持ち主)
			confirm_ports.allowed = [roster = staff_repo.get(), authority](const std::string& user_id) {
				const auto role = roster ? roster->role_of(staff::Platform::discord, user_id) : std::nullopt;
				return staff::authorize_staff_capability(role, authority, staff::Platform::discord, user_id, staff::StaffCapability::merge_pr).allowed;
			};
			confirm_ports.post = [lane = release_lane.get()](std::function<void()> job) { return lane->post(std::move(job)); };
			commands.push_back(notify::confirm_command(std::move(confirm_ports)));
		}
		//部品 (ボタン) の受け手。自分の物なら答えて true。どれも受けなければ答えない
		std::vector<std::function<bool(const notify::ComponentInteraction&)>> buttons;
		if (team_discord) {
			team_lane = std::make_unique<http::SlowLane>(1, 16);
			const teams::Post post = [lane = team_lane.get()](std::function<void()> job) { return lane->post(std::move(job)); };
			commands.push_back(teams::team_role_command(*team_discord, post));
			commands.push_back(teams::team_goal_command(*team_discord, post));
			const auto panel = std::make_shared<teams::PanelButtonDeps>(teams::PanelButtonDeps{team_discord.get(), *discord_notify->guild_id,
				[authority](const std::string& user_id) {
					return staff::decide_staff_capability(authority, staff::Platform::discord, user_id, staff::StaffCapability::session_end).allowed;
				},
				notify::rest_component_responder(*discord_rest)});
			buttons.push_back([panel](const notify::ComponentInteraction& c) { return teams::handle_panel_component(c, *panel); });
		}
		//窓の送信の受け手。自分の物なら答えて true
		std::vector<std::function<bool(const notify::ModalSubmit&)>> modals;
		if (sprint_delivery) {
			const auto input = std::make_shared<sprints::InputDeps>(sprints::InputDeps{sprint_ledger.get(), *discord_notify->guild_id,
				[authority](const std::string& user_id) {
					return staff::decide_staff_capability(authority, staff::Platform::discord, user_id, staff::StaffCapability::session_control).allowed;
				},
				shared::now_ms, shared::random_uuid});
			const auto responder = notify::rest_component_responder(*discord_rest);
			buttons.push_back([input, responder](const notify::ComponentInteraction& c) {
				const auto answer = sprints::answer_button(*input, c);
				if (answer) responder.callback(c, *answer);
				return answer.has_value();
			});
			modals.push_back([input, responder](const notify::ModalSubmit& submit) {
				const auto answer = sprints::answer_modal(*input, submit);
				if (answer) responder.callback(submit.base, *answer);
				return answer.has_value();
			});
		}
		const auto bounty_discord = bounty_runtime ? bounty_runtime->discord_deps() : std::nullopt;
		if (bounty_discord) {
			commands.push_back(bounty::bug_command(*bounty_discord));
			modals.push_back([deps = *bounty_discord](const notify::ModalSubmit& submit) { return bounty::handle_modal(deps, submit); });
		}
		if (private_rooms) commands.push_back(private_rooms->command());
		if (management_runtime && management_runtime->discord_cards()) {
			buttons.push_back([cards = management_runtime->discord_cards()](const notify::ComponentInteraction& c) { return cards->press(c); });
		}
		if (goal_channel) buttons.push_back([goal_channel](const notify::ComponentInteraction& c) { return goal_channel->press(c); });
		if (test_forum_buttons) buttons.push_back([deps = test_forum_buttons](const notify::ComponentInteraction& c) { return notify::handle_test_forum_component(c, *deps); });
		interactions = std::make_unique<notify::InteractionRouter>(std::move(commands), *discord_notify->guild_id, *discord_rest, warn);
		interaction_lane = std::make_unique<http::SlowLane>(2, 32);
		notify::DiscordGatewayOptions options;
		if (!discord_notify->gateway_url.empty()) options.url = discord_notify->gateway_url;
		options.token = discord_notify->rest.token;
		options.warn = warn;
		//人の発言の本文を読むのはチャット中継を点けたときだけ (MESSAGE_CONTENT は特権 intent)
		//依頼窓口 (P7h)・デイリーゴール・チームの議論の投稿も本文を読む
		auto* talks = discussion_runtime && discussion_runtime->active() ? discussion_runtime.get() : nullptr;
		auto* articles = knowledge_runtime && knowledge_runtime->on_discord() ? knowledge_runtime.get() : nullptr;
		auto* desk_window = desk_runtime ? desk_runtime->discord() : nullptr;
		auto* desk_queue = desk_runtime ? desk_runtime->lane() : nullptr;
		if (chat_relay_runtime || desk_window || goal_channel || talks || articles) options.intents = chat_relay::kChatRelayIntents;
		if (articles) options.intents |= 1 << 10;	//📚 を受ける (GUILD_MESSAGE_REACTIONS)
		auto* reactions = reaction_runtime && reaction_runtime->listening() ? reaction_runtime.get() : nullptr;
		if (reactions) options.intents |= app::kReactionIntents;
		auto* router = interactions.get();
		auto* lane_ptr = interaction_lane.get();
		auto* relay = chat_relay_runtime.get();
		options.on_dispatch = [router, lane_ptr, relay, desk_window, desk_queue, goal_channel, talks, articles, reactions, warn, buttons, modals](const notify::GatewayDispatch& dispatch) {
			if (dispatch.type == "INTERACTION_CREATE") {
				const auto guarded = [warn](const std::function<void()>& run) {
					try {
						run();
					} catch (const std::exception& error) {
						warn(std::string("discord control failed: ") + error.what());
					}
				};
				if (auto component = notify::parse_component_interaction(dispatch.data)) {
					if (buttons.empty()) return;
					if (!lane_ptr->post([buttons, guarded, c = std::move(*component)] {
							guarded([&] { (void)std::any_of(buttons.begin(), buttons.end(), [&](const auto& handle) { return handle(c); }); });
						})) {
						warn("discord component interaction dropped (busy)");
					}
					return;
				}
				if (auto modal = notify::parse_modal_submit(dispatch.data)) {
					if (modals.empty()) return;
					if (!lane_ptr->post([modals, guarded, m = std::move(*modal)] {
							guarded([&] { (void)std::any_of(modals.begin(), modals.end(), [&](const auto& handle) { return handle(m); }); });
						})) {
						warn("discord modal dropped (busy)");
					}
					return;
				}
				if (!lane_ptr->post([router, data = dispatch.data] { router->handle(data); })) warn("discord interaction dropped (busy)");
				return;
			}
			if (reactions) reactions->on_dispatch(dispatch);
			//ナレッジフローの監視チャンネルの投稿と 📚 はほかへ回さない
			if (articles && articles->on_dispatch(dispatch)) return;
			//デイリーゴールのチャンネルの投稿はほかへ回さない
			if (goal_channel && goal_channel->on_dispatch(dispatch)) return;
			//依頼窓口のチャンネルの投稿は窓口の列へ
			if (desk_window && dispatch.type == "MESSAGE_CREATE") {
				const auto message = desk::parse_desk_message_create(dispatch.data);
				if (message && desk_window->handles(*message)) {
					if (!desk_queue->post([desk_window, m = *message] { desk_window->on_message(m); })) warn("desk message dropped (busy)");
					return;
				}
			}
			if (talks) talks->observe(dispatch.type, dispatch.data);
			//MESSAGE_CREATE は中継の作業の列へ、チャンネル・スレッドの知らせはスレッドの親を覚えるだけ
			if (relay) relay->on_dispatch(dispatch);
		};
		if (discord_notify->register_commands || talks) {
			auto registered = std::make_shared<std::atomic<bool>>(!discord_notify->register_commands);
			options.on_ready = [router, lane_ptr, registered, talks](const std::string& application_id) {
				if (talks) talks->connected();
				if (registered->exchange(true)) return;
				lane_ptr->post([router, application_id, registered] {
					if (!router->register_commands(application_id)) *registered = false;
				});
			};
		}
		open_gateway = [options = std::move(options), current_gateway]() -> app::BotSwitch::Connection {
			auto created = std::make_unique<notify::DiscordGateway>(options);
			created->start();
			{
				const std::lock_guard lock(current_gateway->mutex);
				current_gateway->gateway = created.get();
			}
			return {created.release(), [current_gateway](void* raw) {
						const std::unique_ptr<notify::DiscordGateway> gateway(static_cast<notify::DiscordGateway*>(raw));
						{
							const std::lock_guard lock(current_gateway->mutex);
							current_gateway->gateway = nullptr;
						}
						gateway->stop();
					}};
		};
		std::cerr << "concordia: discord gateway on (slash commands: /budget /stat /projects /project-code list /prs /rv-prs /ex-run /ex-reboot" <<
			(test_workflow && confirm_service ? " /confirm" : "") << (team_discord ? " /team-role /team-goal" : "") << (bounty_discord ? " /bug" : "") << (private_rooms ? " /hideout" : "") << (discord_notify->register_commands ? ", registering guild commands" : "") << ")\n";
		if (desk_window) std::cerr << "concordia: discord desk channel on (intents GUILDS | GUILD_MESSAGES | MESSAGE_CONTENT)\n";
		if (chat_relay_runtime) {
			chat_relay_runtime->set_bot_user_id([current_gateway]() -> std::optional<std::string> {
				const std::lock_guard lock(current_gateway->mutex);
				return current_gateway->gateway ? current_gateway->gateway->bot_user_id() : std::nullopt;
			});
			std::cerr << "concordia: discord chat relay on (intents GUILDS | GUILD_MESSAGES | MESSAGE_CONTENT)\n";
		}
	}
	app::BotSwitch discord_switch(std::move(open_gateway));
	app::BotSwitch::Open open_slack;
	if (slack_runtime && slack_runtime->config().socket_mode) {
		open_slack = [runtime = slack_runtime.get()]() -> app::BotSwitch::Connection {
			runtime->start();
			return {runtime, [](void* raw) { static_cast<slack::Runtime*>(raw)->stop(); }};
		};
	}
	app::BotSwitch slack_switch(std::move(open_slack));
	deps.bot_admin.tables = config_tables.get();
	deps.bot_admin.env = &env;
	deps.bot_admin.writable = admin_settings_writable;
	deps.bot_admin.discord = &discord_switch;
	deps.bot_admin.slack = &slack_switch;
	deps.bot_admin.log = log;
	deps.integration_admin.tables = config_tables.get();
	deps.integration_admin.env = &env;
	deps.integration_admin.writable = admin_settings_writable;
	deps.integration_admin.projects = project_codes.get();
	if (kept_db_path) {
		deps.integration_admin.open_db = [path = *kept_db_path, db_options = kept_db_options]() -> std::optional<lapilli::sqlite::Database> {
			return lapilli::sqlite::Database::open(path, db_options);
		};
	}
	deps.integration_admin.log = log;
	deps.prs = pr_route_deps;
	if (const auto token = deps.notify_tokens.find("revisor"); token != deps.notify_tokens.end()) revisor_write_deps.notice_token = token->second;
	deps.revisor_write = std::move(revisor_write_deps);
	deps.testing = testing_deps;
	deps.deploy.enabled = deploy_notices;
	deps.deploy.runtime = deploy_runtime.get();
	deps.deploy.desk = notice_desk.get();
	deps.deploy.loopback_host = app::is_loopback_host(host);
	deps.deploy.log = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
	deps.test_forum.enabled = test_forum_sync != nullptr;
	deps.privacy.enabled = privacy_enabled;
	deps.privacy.db = retention_runtime ? &retention_runtime->db() : nullptr;
	deps.privacy.db_mutex = retention_runtime ? &retention_runtime->mutex() : nullptr;
	deps.privacy.policy = retention_policy;
	deps.privacy.now_ms = shared::now_ms;
	deps.privacy.log = log;
	deps.admin_settings.tables = config_tables.get();
	deps.admin_settings.env = &env;
	deps.admin_settings.writable = admin_settings_writable;
	deps.admin_settings.log = log;
	deps.web = static_site.get();
	if (test_forum_purge) {
		auto* purge = test_forum_purge.get();
		deps.test_forum.request_purge = [purge, test_forum_purge_requested](const std::optional<std::string>& subsidiary_id) {
			//子会社の掲示 (その会社の Bot が消す) は P9。本社の Bot は自社の分だけを消す (TS 版と同じ)
			if (subsidiary_id) {
				std::cerr << "concordia: test forum purge for a subsidiary is not handled here (subsidiaries are not ported yet)\n";
				return;
			}
			test_forum_purge_requested->store(true);
			purge->trigger();
		};
	}
	//Actio のチャット連携 (計画の決定 61)。共有秘密を渡したときだけ答える。Discord・Slack を待つので専用の列で (同時に 4 つ、5 つめは 429)
	std::unique_ptr<actio::ChatProxy> chat_proxy;
	std::unique_ptr<http::SlowLane> chat_lane;
	try {
		const auto read = [&env](const char* name) { return env.get(name); };
		deps.actio_chat.secret = actio::read_chat_secret(read);
		const auto destinations = actio::read_chat_destinations(read);
		if (!deps.actio_chat.secret.empty() && org_store && config_tables) {
			const auto slack_token = slack_runtime ? std::optional(slack_runtime->config().bot_token) : std::nullopt;
			actio::ChatProxy::Deps chat;
			chat.credentials = [store = org_store.get(), tables = config_tables.get(), &env, box = pr_secret_box.get(), destinations, slack_token](const actio::ChatRequest& request) {
				const auto stored = tables->snapshot();
				const auto discord = [&](const char* name) -> std::optional<std::string> {
					const auto value = settings::discord_env_with_db(stored, env, name);
					return value && !value->empty() ? value : std::nullopt;
				};
				const actio::HeadquartersChat headquarters{discord("CONCORDIA_DISCORD_TOKEN"), discord("CONCORDIA_DISCORD_ENABLED") == "1", discord("CONCORDIA_DISCORD_GUILD_ID"), slack_token};
				return actio::chat_credentials(*store, destinations, headquarters, [box](const std::string& value) { return deploy::read_discord_setting(value, box); }, request);
			};
			chat.fetch = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
			chat.now_ms = shared::now_ms;
			chat_proxy = std::make_unique<actio::ChatProxy>(std::move(chat));
			deps.actio_chat.proxy = chat_proxy.get();
			chat_lane = std::make_unique<http::SlowLane>(5, 16);
			std::cerr << "concordia: actio chat relay on (/v1/actio-chat/request)\n";
		}
	} catch (const std::exception& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
	const auto cut_site = deps.federation_sites.disconnect_site;	//拠点の接続を切り、写しも片付ける (接続の申請も使う)
	const http::Routes routes(std::move(deps));
	//外の源を読む口は I/O の糸から外す (2 本、待ち 16 件まで)
	http::SlowLane lane(2, 16);
	//審査のサービスへ書く口 (マージは最長 180 秒) と、入口で Cernere に問い合わせうる公開側の要求は、互いにも上の列にも待たせない
	http::SlowLane revisor_lane(2, 16);
	http::SlowLane public_lane(4, 64);

	lapilli::http::ServerOptions options;
	options.host = host;
	options.port = static_cast<std::uint16_t>(port);
	options.limits.handler_timeout = std::chrono::milliseconds(30000);
	//公開側の要求は Cernere に問い合わせて待つので、/v1/gen5/... と同じく作業の列で答える
	//LINE の受け口 (/hooks/line/...) は SSO を通さず、専用の作業の列で答える
	const auto answer_request = [&routes, &access](const lapilli::http::ServerRequest& request) {
		return http::answer(access,
			[&routes](const lapilli::http::ServerRequest& r, const http::RequestContext& context) { return routes.handle(r, context); }, request);
	};
	lapilli::http::Handler handler = http::divert(answer_request,
		[](const lapilli::http::ServerRequest& request) {
			//Actio を読み書きする口 (一覧・棚卸し・確認チェックシート) も I/O の糸から外す
			return request.path.rfind("/v1/gen5/", 0) == 0 || request.path.rfind("/v1/taskflow/", 0) == 0 ||
				request.path.rfind("/v1/admin/taskflow-", 0) == 0 || http::pr_route_needs_lane(request) ||
				http::testing_needs_lane(request) || http::deploy_events_need_lane(request) || http::desk_routes_need_lane(request) ||
				http::instructions_routes_need_lane(request) || http::session_routes_need_lane(request) ||
				http::bot_admin_needs_lane(request) || http::project_codes_need_lane(request) ||
				http::service_status_needs_lane(request) || http::org_routes_need_lane(request) || http::owner_entry_needs_lane(request) ||
				http::discussion_routes_need_lane(request) || http::github_routes_need_lane(request) || http::bounty_routes_need_lane(request);
		},
		lane, http::lane_handler(answer_request, [&access](const lapilli::http::ServerRequest& request) { return access.needs_lane(request); }, public_lane));
	handler = http::divert(answer_request, http::revisor_write_needs_lane, revisor_lane, std::move(handler));
	//確認の操作 (POST /v1/confirm/start|ok|ng) は確認の列で順に答える (ビルド・起動の切り替えを重ねない)。
	//30 秒で答えられなければ server が 503 handler_timeout を返すが、操作は列で最後まで続く (結果は GET /v1/confirm で見る)
	if (release_lane) {
		auto confirm_handler = http::lane_handler(answer_request, [](const lapilli::http::ServerRequest&) { return true; }, *release_lane);
		handler = [&access, general = std::move(handler), confirm_handler = std::move(confirm_handler)](lapilli::http::ServerRequest&& request,
					  lapilli::http::Responder responder) {
			//トークンの無い要求は列に入れず、すぐ断る
			if (http::is_confirm_action(request) && access.admin_actor(request) == web_sso::AdminActor::Allowed) {
				confirm_handler(std::move(request), std::move(responder));
			} else {
				general(std::move(request), std::move(responder));
			}
		};
	}
	if (chat_lane) {
		auto chat_handler = http::lane_handler(answer_request, [](const lapilli::http::ServerRequest&) { return true; }, *chat_lane);
		handler = [general = std::move(handler), chat_handler = std::move(chat_handler)](lapilli::http::ServerRequest&& request, lapilli::http::Responder responder) {
			if (http::is_actio_chat(request)) chat_handler(std::move(request), std::move(responder));
			else general(std::move(request), std::move(responder));
		};
	}
	//時間のかかる操作を、画面と CLI がチェーンとして始められるようにする (spec/feature/screen-chains.md)
	std::unique_ptr<chain::ScreenChains> screen_chains;
	if (env.get("CONCORDIA_SCREEN_CHAINS").value_or("0") == "1") {
		if (!kept_db_path) {
			std::cerr << "concordia: CONCORDIA_SCREEN_CHAINS=1 needs CONCORDIA_DB_PATH\n";
			return 2;
		}
		chain::ScreenChainsOptions screen_options;
		screen_options.access = &access;
		screen_options.answer = answer_request;
		//確認の操作は、チェーンで頼まれても確認の列で順に動かす
		screen_options.lane = [confirm_lane = release_lane.get()](const lapilli::http::ServerRequest& request) { return http::is_confirm_action(request) ? confirm_lane : nullptr; };
		screen_options.log = log;
		try {
			screen_chains = std::make_unique<chain::ScreenChains>(std::move(screen_options), lapilli::sqlite::Database::open(*kept_db_path, kept_db_options));
		} catch (const std::exception& error) {
			std::cerr << "concordia: database (screen chains): " << error.what() << "\n";
			return 2;
		}
		handler = screen_chains->wrap(std::move(handler));
		std::cerr << "concordia: screen chains on (/api/chains, /ws/chains)\n";
	}
	//個人の画面 (spec/feature/custom-frontend.md)。2 つの設定がそろった時だけ開く。今ある口をそのまま読むので、routes の後に作る
	std::optional<custom_frontend::FrontConfig> front_config;
	{
		auto read = custom_frontend::read_front_config(env);
		if (!read) {
			std::cerr << "concordia: " << read.error() << "\n";
			return 2;
		}
		front_config = *read;
		if (front_config && !(kept_db_path && sso_config)) {
			std::cerr << "concordia: CONCORDIA_FRONT_URL needs CONCORDIA_DB_PATH and the Cernere login (CONCORDIA_WEB_PUBLIC_HOST)\n";
			return 2;
		}
		if (front_config && front_config->url.host == sso_config->public_host) {
			std::cerr << "concordia: CONCORDIA_FRONT_URL must not be the public host of the screens\n";
			return 2;
		}
	}
	//まだ登録の無い拠点からの接続の申請 (spec/feature/federation-join.md)。3 つの設定がそろった時だけ開く
	std::optional<federation_join::JoinConfig> join_config;
	{
		auto read = federation_join::read_join_config(env);
		if (!read) {
			std::cerr << "concordia: " << read.error() << "\n";
			return 2;
		}
		join_config = *read;
		if (join_config && !(kept_db_path && sso_config && federation_runtime)) {
			std::cerr << "concordia: CONCORDIA_FEDERATION_ENTRANCE_URL needs CONCORDIA_DB_PATH, CONCORDIA_FEDERATION_LISTEN=1 and the Cernere login (CONCORDIA_WEB_PUBLIC_HOST)\n";
			return 2;
		}
		if (join_config && join_config->url.host == sso_config->public_host) {
			std::cerr << "concordia: CONCORDIA_FEDERATION_ENTRANCE_URL must not be the public host of the screens\n";
			return 2;
		}
	}
	//運営エンジン (ANA-Cc、spec/feature/ana-cc.md §5)。CONCORDIA_ANA=1 のときだけ組み立て、/ana と /v1/ana の要求をここで分ける。
	//  始めるのは待ち受けの後。設定が壊れていれば起動しない
	std::unique_ptr<ana::surface::Runtime> ana_runtime;
	{
		auto ana_config = ana::surface::read_config(env, config::take_secret_env);
		if (!ana_config) {
			std::cerr << "concordia: ana: " << ana_config.error().text() << "\n";
			return 2;
		}
		if (*ana_config) {
			ana::surface::RuntimeDeps ana_deps;
			ana_deps.revisor_base_url = [&revisor_reader] { return revisor_reader.base_url(); };
			ana_deps.tasks = federation_runtime ? &federation_runtime->ledger() : nullptr;
			ana_deps.observations = &nexus_observations;
			ana_deps.cards = card_repo.get();
			ana_deps.basis = [&actio_runtime](const ana::TaskRef& ref) { return ana::ActioBasisReader(actio_runtime->request(), actio_runtime->binding_reader()).read(ref); };
			ana_deps.web_base = sso_config && (*ana_config)->public_host ? "https://" + sso_config->public_host : "http://" + host + ":" + std::to_string(port);
			ana_deps.loops_page = loops_runtime != nullptr;
			ana_deps.fronts_page = front_config.has_value();
			ana_deps.joins_page = join_config.has_value();
			ana_deps.jobs = session_run_runtime ? &session_run_runtime->ledger() : nullptr;
			ana_deps.owner = mode.owner_cernere_user_id.value_or("");
			ana_deps.log = log;
			//判定の記録は、試行の番号がランナーに渡るまで受けない (spec/feature/harness-ledger.md 第 5 章)
			ana_deps.control = [mirror = state_mirror_runtime.get()](const auto&) { return control_view::board(mirror != nullptr ? mirror->mirror().view() : lapilli::Json(), nullptr, shared::now_ms()); };
			try {
				ana_runtime = std::make_unique<ana::surface::Runtime>(std::move(**ana_config), std::move(ana_deps));
				if (loops_runtime) loops_runtime->use_ana([runtime = ana_runtime.get()] { return ana::surface::runs_view(*runtime, 50); });
			} catch (const std::exception& error) {
				std::cerr << "concordia: ana: " << error.what() << "\n";
				return 2;
			}
			handler = ana::surface::wrap(*ana_runtime, mode, access, std::move(handler));
			std::cerr << "concordia: ana operations on (/ana, /v1/ana)\n";
		}
	}
	std::unique_ptr<custom_frontend::Runtime> front_runtime;
	if (front_config) {
		try {
			custom_frontend::WorkflowPort workflows;
			//運営の画面を公開側に開いていない時は、ここからも開かない
			if (ana_runtime && ana_runtime->config().public_host && ana_runtime->workflows() != nullptr) workflows = custom_frontend::ana_workflows(*ana_runtime);
			front_runtime = std::make_unique<custom_frontend::Runtime>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options), *front_config,
				custom_frontend::Runtime::Parts{.public_host = sso_config->public_host,
					.dispatch = [&routes](const lapilli::http::ServerRequest& request, const http::RequestContext& context) { return routes.handle(request, context); },
					.workflows = std::move(workflows), .loops_page = loops_runtime != nullptr, .operations_page = ana_runtime && ana_runtime->config().public_host, .joins_page = join_config.has_value(),
					.clock = {shared::now_ms, shared::random_uuid}, .log = log});
		} catch (const std::exception& error) {
			std::cerr << "concordia: custom frontends: " << error.what() << "\n";
			return 2;
		}
		handler = front_runtime->wrap(access, std::move(handler));
	}
	std::unique_ptr<federation_join::Runtime> join_runtime;
	if (join_config) {
		try {
			join_runtime = std::make_unique<federation_join::Runtime>(lapilli::sqlite::Database::open(*kept_db_path, kept_db_options), *join_config,
				federation_join::Runtime::Parts{.federation = federation_runtime.get(), .public_host = sso_config->public_host,
					.is_owner = sso_link ? std::function<bool(const std::string&)>([&sso_link](const std::string& user) { return sso_link->is_linker(user); }) : nullptr,
					.check_join = std::move(check_join), .disconnect = cut_site, .loops_page = loops_runtime != nullptr,
					.operations_page = ana_runtime && ana_runtime->config().public_host, .fronts_page = front_config.has_value(), .clock = {shared::now_ms, shared::random_uuid}, .log = log});
		} catch (const std::exception& error) {
			std::cerr << "concordia: federation join: " << error.what() << "\n";
			return 2;
		}
		handler = join_runtime->wrap(access, std::move(handler));
	}
	//Cc 自身の画面を、宣言から描いて出す (spec/feature/declarative-ui.md)。今ある口をそのまま読み書きするので、全部の口ができた後に作る
	std::unique_ptr<declarative_ui::Runtime> ui_runtime;
	if (const auto wanted = env.get("CONCORDIA_DECLARATIVE_UI").value_or("0"); wanted == "1") {
		declarative_ui::Service::Options ui_options;
		ui_options.dispatch = [&routes, &mode, front = front_runtime.get(), joins = join_runtime.get(), ana = ana_runtime.get()](const lapilli::http::ServerRequest& request, const http::RequestContext& context) {
			if (front != nullptr && custom_frontend::Screens::owns(request.path)) return front->screens().handle(request, context);
			if (joins != nullptr && federation_join::Screens::owns(request.path)) return joins->screens().handle(request, context);
			if (ana != nullptr && ana::surface::owns(request.path)) return ana::surface::handle(*ana, mode, request, context);
			return routes.handle(request, context);
		};
		//確認の操作は確認の列で、運営の要求は運営の列で、宣言の画面から頼まれても順に動かす
		ui_options.lane = [confirm_lane = release_lane.get(), ana = ana_runtime.get()](const lapilli::http::ServerRequest& request) -> http::SlowLane* {
			if (ana != nullptr && ana::surface::owns(request.path)) return &ana->lane();
			return http::is_confirm_action(request) ? confirm_lane : nullptr;
		};
		ui_options.now_ms = shared::now_ms;
		ui_options.log = log;
		ui_runtime = std::make_unique<declarative_ui::Runtime>(std::move(ui_options));
		handler = ui_runtime->wrap(access, std::move(handler));
		std::cerr << "concordia: declarative screens on (/ui)\n";
	} else if (wanted != "0" && !wanted.empty()) {
		std::cerr << "concordia: CONCORDIA_DECLARATIVE_UI must be 1 or 0\n";
		return 2;
	}
	if (line_runtime) handler = line_runtime->wrap(std::move(handler));
	if (cron_runtime) handler = cron_runtime->wrap(std::move(handler));	//外部エージェントは専用の鍵で来るので、SSO より前
	if (session_repo) {
		http::WsServerDeps ws;
		ws.sessions = session_repo.get();
		ws.authorize_upgrade = [&access](const lapilli::http::ServerRequest& request) {
			if (!http::direct_local(request, {})) return false;
			const auto auth = access.resolve(request);
			return !auth.denied && http::local_operator(request, auth.context);
		};
		handler = http::with_session_ws(std::move(handler), std::move(ws));
	}
	std::unique_ptr<http::LoginDoor> login_door;
	if (sso_link) {
		login_door = std::make_unique<http::LoginDoor>(*sso_link, http::LoginDoor::Options{.now = [] { return shared::now_ms() / 1000; }, .log = log});
		handler = login_door->wrap(std::move(handler));
	}
	name_options.log = log;
	handler = http::name_gate(std::move(name_options), std::move(handler));	//知らない名前の要求は、どの口にも着く前に断る
	lapilli::http::Server server(options, std::move(handler));
	try {
		const auto bound = server.listen();
		std::cerr << "concordia: listening on " << host << ":" << bound << " (mode " << config::mode_name(mode.mode)
				  << (session_repo ? ", ws /ws on the same port" : "") << ")\n";
	} catch (const lapilli::http::ServerError& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 1;
	}
	//自動接続のときは、つながるまで、ほかの口を開けない。つながれば、起動し直さずに開く (spec/feature/cernere-link.md)
	const auto when_linked = [&sso_link](std::function<void()> start) {
		if (sso_link) sso_link->when_linked(std::move(start));
		else start();
	};
	if (federation_runtime) {
		try {
			when_linked([&federation_runtime] {
				const auto bound = federation_runtime->start();
				std::cerr << "concordia: federation listener on port " << bound << " (task distribution only)\n";
			});
		} catch (const std::exception& error) {
			std::cerr << "concordia: " << error.what() << "\n";
			return 1;
		}
	}
	if (line_runtime) std::cerr << "concordia: line webhook relay on /hooks/line/:channel\n";
	if (ana_runtime) {
		try {
			ana_runtime->start();
		} catch (const std::exception& error) {
			std::cerr << "concordia: " << error.what() << "\n";
			return 1;
		}
	}
	if (join_runtime) {
		try {
			when_linked([&join_runtime, &join_config] {
				join_runtime->start();
				std::cerr << "concordia: takes connection requests from " << join_config->url.base << " on 127.0.0.1:" << join_config->port << " and their links on 127.0.0.1:" << join_config->ws_port << " (put the TLS entrance in front of them)\n";
			});
		} catch (const std::exception& error) {
			std::cerr << "concordia: " << error.what() << "\n";
			return 1;
		}
	}
	if (front_runtime) {
		try {
			when_linked([&front_runtime, &front_config] {
				front_runtime->start();
				std::cerr << "concordia: takes custom frontends from " << front_config->url.base << " on 127.0.0.1:" << front_config->port << " (put the TLS entrance in front of it)\n";
			});
		} catch (const std::exception& error) {
			std::cerr << "concordia: " << error.what() << "\n";
			return 1;
		}
	}
	server.stop_on_signals();
	reader.start();
	if (gen5_driver) gen5_driver->start();
	if (reminders) reminders->start();
	if (triage_runtime) triage_runtime->start();
	if (status_channel) status_channel->start();
	if (subsidiary_status_channels) subsidiary_status_channels->start();
	if (team_discord) team_discord->start();
	if (sprint_tick) sprint_tick->start();
	if (bounty_runtime) bounty_runtime->start();
	if (work_budget) work_budget->start();
	if (daily_goals) daily_goals->start();
	if (discussion_runtime) discussion_runtime->start();
	if (knowledge_runtime) knowledge_runtime->start();
	if (proposal_runtime) proposal_runtime->start();
	if (private_rooms) private_rooms->start();
	if (director_runtime) director_runtime->start();
	if (cron_runtime) cron_runtime->start();
	if (management_runtime) management_runtime->start();
	if (delivery_health) delivery_health->start();
	if (issue_runs) issue_runs->start();
	if (auto_loop_runtime) auto_loop_runtime->start();
	if (session_run_runtime) session_run_runtime->start();
	if (gate_runtime) when_linked([&gate_runtime] { gate_runtime->start(); });
	if (loops_runtime) loops_runtime->start();
	if (event_feed_runtime) event_feed_runtime->start();
	if (pr_full_sync) pr_full_sync->start();
	if (pr_reconcile) pr_reconcile->start();
	if (release_cards) release_cards->start();
	if (pr_queue_channel) pr_queue_channel->start();
	if (test_forum_sync) test_forum_sync->start();
	if (retention_runtime) retention_runtime->start();
	nexus_inbound->start();
	session_chat->start();
	if (test_forum_purge) test_forum_purge->start();
	if (conflux_tick) conflux_tick->start();
	if (notice_poll) notice_poll->start();
	if (self_deployment) self_deployment->start();
	if (notice_desk) notice_desk->resume();
	if (desk_runtime) desk_runtime->start();
	for (auto* bot : {&discord_switch, &slack_switch}) {
		if (const auto started = bot->start(); !started.ok) std::cerr << "concordia: bot connection failed: " << started.error.value_or(started.status) << "\n";
	}
	if (slack_switch.available()) std::cerr << "concordia: slack socket mode on (/concordia stat / prs / help)\n";
	server.run();
	if (login_door) login_door->stop();
	if (sso_link) sso_link->close();
	//Excubitor の終わりを待っている列を起こす。続きは、控えた仕事から次の起動で行う
	if (ui_runtime) ui_runtime->stop();
	if (front_runtime) front_runtime->stop();
	if (join_runtime) join_runtime->stop();
	if (gate_runtime) gate_runtime->stop();
	if (chain_runtime) chain_runtime->stop();
	slack_switch.stop();
	discord_switch.stop();
	if (interaction_lane) interaction_lane->stop();
	if (chat_lane) chat_lane->stop();
	*sprint_stopped = true;
	if (sprint_tick) sprint_tick->stop();
	if (bounty_runtime) bounty_runtime->stop();
	if (work_budget) work_budget->stop();
	if (session_run_runtime) session_run_runtime->stop();
	if (event_feed_runtime) event_feed_runtime->stop();
	if (loops_runtime) loops_runtime->stop();
	if (auto_loop_runtime) auto_loop_runtime->stop();
	if (daily_goals) daily_goals->stop();
	if (discussion_runtime) discussion_runtime->stop();	//AI の呼び出しを先に止めてから
	if (cron_runtime) cron_runtime->stop();	//提案より先に
	if (knowledge_runtime) knowledge_runtime->stop();
	if (proposal_runtime) proposal_runtime->stop();
	if (reaction_runtime) reaction_runtime->stop();
	if (director_runtime) director_runtime->stop();
	if (private_rooms) private_rooms->stop();
	if (delivery_health) delivery_health->stop();
	if (issue_runs) issue_runs->stop();
	if (management_runtime) management_runtime->stop();
	if (team_lane) team_lane->stop();
	if (desk_runtime) desk_runtime->stop();
	if (ex_lane) ex_lane->stop();
	if (release_lane) release_lane->stop();
	checkout_stopping->store(true);
	if (checkout_lane) checkout_lane->stop();
	if (self_deployment) self_deployment->stop();
	if (notice_desk) notice_desk->stop();
	if (release_cards) release_cards->stop();
	if (chat_relay_runtime) chat_relay_runtime->stop();
	if (status_channel) status_channel->stop();
	if (subsidiary_status_channels) subsidiary_status_channels->stop();
	//取り込み・同期はキューのチャンネルを書き直させるので先に止める
	if (pr_full_sync) pr_full_sync->stop();
	if (pr_reconcile) pr_reconcile->stop();
	if (pr_queue_channel) pr_queue_channel->stop();
	if (test_forum_purge) test_forum_purge->stop();
	if (test_forum_sync) test_forum_sync->stop();
	nexus_inbound->stop();
	session_chat->stop();
	if (retention_runtime) retention_runtime->stop();
	//巡回はマージの受付と Gen5 の送り手へ知らせるので、送り手より先に止める
	if (notice_poll) notice_poll->stop();
	if (conflux_worker) conflux_worker->stop();
	if (conflux_tick) conflux_tick->stop();
	if (reminders) reminders->stop();
	if (federation_runtime) federation_runtime->stop();
	if (line_runtime) line_runtime->stop();
	if (gen5_driver) gen5_driver->stop();
	reader.stop();
	if (ana_runtime) ana_runtime->stop();
	if (screen_chains) screen_chains->stop();
	lane.stop();
	revisor_lane.stop();
	public_lane.stop();
	//登録の変更と操作の知らせを受ける糸を止めてから
	if (team_discord) team_discord->stop();
	//HTTP の糸を止めてから、棚卸しの見回りと一覧の読み直しを止める
	if (triage_runtime) triage_runtime->stop();
	overview_cache.stop();
	//カードを開きうる糸 (Hub の読み取り・HTTP) を止めてから、待っている知らせを送り終えて止める
	if (web_push_runtime) web_push_runtime->stop();
	return 0;
}
