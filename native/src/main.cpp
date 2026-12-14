// Concordia (C++ 版) の入口。
// 動作モードを確かめ、Hub の設定を読み、HTTP の口と Hub の読み取りを始める。
// 本番の Concordia と入れ替える作業 (P10) は人の指示を待つ。ここでは起動の形だけを用意する。
#include "app/health.hpp"
#include "chat_relay/runtime.hpp"
#include "config/env.hpp"
#include "config/mode.hpp"
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"
#include "excubitor/client.hpp"
#include "federation/ledger_distributor.hpp"
#include "federation/runtime.hpp"
#include "control_cards/reminder.hpp"
#include "notify/discord_config.hpp"
#include "notify/discord_commands.hpp"
#include "notify/discord_gateway.hpp"
#include "notify/discord_interactions.hpp"
#include "notify/discord_rest.hpp"
#include "notify/status_channel.hpp"
#include "service_status/client.hpp"
#include "service_status/publisher.hpp"
#include "slack/runtime.hpp"
#include "shared/periodic.hpp"
#include "nexus/answers.hpp"
#include "nexus/intake.hpp"
#include "projects/registry.hpp"
#include "pr/channel.hpp"
#include "pr/commands.hpp"
#include "pr/gh.hpp"
#include "pr/records.hpp"
#include "pr/revisor.hpp"
#include "pr/sync.hpp"
#include "shared/secret_box.hpp"
#include "actio/runtime.hpp"
#include "gen5/actio_tasks.hpp"
#include "gen5/conflux_client.hpp"
#include "gen5/driver_runtime.hpp"
#include "gen5/excubitor_services.hpp"
#include "gen5/project_config.hpp"
#include "gen5/sqlite_sources.hpp"
#include "gen5/status_service.hpp"
#include "taskflow/overview.hpp"
#include "taskflow/repository.hpp"
#include "taskflow/runtime.hpp"
#include "http/access.hpp"
#include "http/routes.hpp"
#include "http/slow_lane.hpp"
#include "line_webhook/runtime.hpp"
#include "hub/hub_board.hpp"
#include "hub/hub_card_sink.hpp"
#include "hub/hub_config.hpp"
#include "hub/hub_reader.hpp"
#include "hub/notify_throttle.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"
#include "staff/owner_principal.hpp"
#include "staff/repository.hpp"
#include "web_sso/admin_actor.hpp"
#include "web_sso/config.hpp"
#include "web_sso/project_channel.hpp"
#include "web_sso/session.hpp"
#include "web_push/reminder_fanout.hpp"
#include "web_push/runtime.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <cstdlib>
#include <filesystem>
#include <functional>
#include <algorithm>
#include <iostream>
#include <memory>
#include <set>

int main() {
	using namespace concordia;
	const config::ProcessEnv env;
	config::ModeDecision mode;
	try {
		mode = config::resolve_mode(env);
	} catch (const config::ModeError& error) {
		std::cerr << "concordia: refused to start (" << config::mode_error_code_name(error.code()) << "): " << error.what() << "\n";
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
	if (sso_config) {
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
	access_options.client = sso_client.get();
	//管理トークンは取り出したら env から消す (TS 版 admin-token-env.ts と同じ)
	access_options.admin_token = config::take_secret_env(web_sso::kAdminTokenEnv);
	const http::Access access(std::move(access_options));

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
	std::unique_ptr<projects::ProjectCodesRepository> project_codes;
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
			//project code の登録簿 (計画の決定 37、P7a)。TS 版と同じ project_codes・project_code_renames を読むだけ
			auto project_db = lapilli::sqlite::Database::open(*db_path, db_options);
			projects::ensure_project_codes_schema(project_db);
			project_codes = std::make_unique<projects::ProjectCodesRepository>(std::move(project_db));
			kept_db_path = *db_path;
			kept_db_options = db_options;
		} catch (const std::exception& error) {
			std::cerr << "concordia: database: " << error.what() << "\n";
			return 2;
		}
	} else {
		std::cerr << "concordia: CONCORDIA_DB_PATH is not set; hub cards are kept in memory only\n";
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
				[repo, fetch, config, pr_warn, pr_changed] {
					const auto result = pr::run_reconcile(*repo, fetch, config, pr_warn, pr_changed);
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
	deps.cards = card_repo.get();
	deps.staff.repo = staff_repo.get();
	deps.project_codes.repo = project_codes.get();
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
	//管制カードの催促 (計画の決定 28、P6a)。Discord の管制チャンネルへ REST で出す。持ち主の付いたカードは出さない
	std::optional<notify::DiscordNotifyConfig> discord_notify;
	try {
		discord_notify = notify::read_discord_notify_env([&env](const char* name) { return env.get(name); });
	} catch (const std::invalid_argument& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 2;
	}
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
	if (card_repo && (discord_notify || web_push_runtime || slack_runtime)) {
		auto* repo = card_repo.get();
		auto* rest = discord_rest.get();
		const auto warn = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		web_push::ReminderFanout fanout;
		fanout.warn = warn;
		if (discord_notify) {
			const std::string channel = discord_notify->control_channel_id;
			fanout.discord = [rest, channel, warn](const control_cards::ReminderInput& input) -> std::optional<std::string> {
				//個人のカード (持ち主付き) は共有のチャンネルに出さない。見る口は持ち主と管理者だけ (M7)
				if (input.card.owner_user_id) return std::nullopt;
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
	if (discord_notify && discord_notify->status_channel_id) {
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
		status_publisher = std::make_unique<service_status::StatusPublisher>(notify::discord_status_store(*discord_config),
			notify::discord_status_port(*discord_rest, *discord_notify->status_channel_id),
			[] {
				auto id = shared::random_uuid();
				id.erase(std::remove(id.begin(), id.end(), '-'), id.end());
				return id.substr(0, 24);
			});
		const auto warn = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		auto* client = status_client.get();
		auto* publisher = status_publisher.get();
		auto* config = discord_config.get();
		status_channel = std::make_unique<shared::Periodic>("service status channel", std::chrono::milliseconds(60000),
			[client, publisher, config, warn] {
				notify::refresh_status_channel(notify::StatusChannelPorts{
					[client] { return client->get(); }, *publisher, *config,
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
	//Discord の Gateway と slash コマンド (計画の決定 30、P6b)。CONCORDIA_DISCORD_GATEWAY=1 のときだけつなぐ
	std::unique_ptr<notify::InteractionRouter> interactions;
	std::unique_ptr<http::SlowLane> interaction_lane;
	std::unique_ptr<notify::DiscordGateway> gateway;
	if (discord_notify && discord_notify->gateway) {
		const auto warn = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
		const auto read_projects = notify::project_rows_reader(project_codes.get());
		std::vector<notify::SlashCommand> commands{notify::budget_command(), notify::stat_command(read_stat),
			notify::projects_command(read_projects), notify::project_code_command(read_projects), notify::prs_command(pr_local_get),
			notify::rv_prs_command(pr_local_get)};
		interactions = std::make_unique<notify::InteractionRouter>(std::move(commands), *discord_notify->guild_id, *discord_rest, warn);
		interaction_lane = std::make_unique<http::SlowLane>(2, 32);
		notify::DiscordGatewayOptions options;
		if (!discord_notify->gateway_url.empty()) options.url = discord_notify->gateway_url;
		options.token = discord_notify->rest.token;
		options.warn = warn;
		//人の発言の本文を読むのはチャット中継を点けたときだけ (MESSAGE_CONTENT は特権 intent)
		if (chat_relay_runtime) options.intents = chat_relay::kChatRelayIntents;
		auto* router = interactions.get();
		auto* lane_ptr = interaction_lane.get();
		auto* relay = chat_relay_runtime.get();
		options.on_dispatch = [router, lane_ptr, relay, warn](const notify::GatewayDispatch& dispatch) {
			if (dispatch.type == "INTERACTION_CREATE") {
				if (!lane_ptr->post([router, data = dispatch.data] { router->handle(data); })) warn("discord interaction dropped (busy)");
				return;
			}
			//MESSAGE_CREATE は中継の作業の列へ、チャンネル・スレッドの知らせはスレッドの親を覚えるだけ
			if (relay) relay->on_dispatch(dispatch);
		};
		if (discord_notify->register_commands) {
			auto registered = std::make_shared<std::atomic<bool>>(false);
			options.on_ready = [router, lane_ptr, registered](const std::string& application_id) {
				if (registered->exchange(true)) return;
				lane_ptr->post([router, application_id, registered] {
					if (!router->register_commands(application_id)) *registered = false;
				});
			};
		}
		gateway = std::make_unique<notify::DiscordGateway>(std::move(options));
		std::cerr << "concordia: discord gateway on (slash commands: /budget /stat /projects /project-code list /prs /rv-prs" <<
			(discord_notify->register_commands ? ", registering guild commands" : "") << ")\n";
		if (chat_relay_runtime) {
			auto* gw = gateway.get();
			chat_relay_runtime->set_bot_user_id([gw] { return gw->bot_user_id(); });
			std::cerr << "concordia: discord chat relay on (intents GUILDS | GUILD_MESSAGES | MESSAGE_CONTENT)\n";
		}
	}
	deps.prs = pr_route_deps;
	const http::Routes routes(std::move(deps));
	//外の源を読む口は I/O の糸から外す (2 本、待ち 16 件まで)
	http::SlowLane lane(2, 16);

	lapilli::http::ServerOptions options;
	options.host = host;
	options.port = static_cast<std::uint16_t>(port);
	options.limits.handler_timeout = std::chrono::milliseconds(30000);
	//公開側の要求は Cernere に問い合わせて待つので、/v1/gen5/... と同じく作業の列で答える
	//LINE の受け口 (/hooks/line/...) は SSO を通さず、専用の作業の列で答える
	auto handler = http::lane_handler(
		[&routes, &access](const lapilli::http::ServerRequest& request) {
			return http::answer(access,
				[&routes](const lapilli::http::ServerRequest& r, const http::RequestContext& context) { return routes.handle(r, context); },
				request);
		},
		[&access](const lapilli::http::ServerRequest& request) {
			//Actio を読み書きする口 (一覧・棚卸し・確認チェックシート) も I/O の糸から外す
			return request.path.rfind("/v1/gen5/", 0) == 0 || request.path.rfind("/v1/taskflow/", 0) == 0 ||
				request.path.rfind("/v1/admin/taskflow-", 0) == 0 || http::pr_route_needs_lane(request) || access.needs_lane(request);
		},
		lane);
	if (line_runtime) handler = line_runtime->wrap(std::move(handler));
	lapilli::http::Server server(options, std::move(handler));
	try {
		const auto bound = server.listen();
		std::cerr << "concordia: listening on " << host << ":" << bound << " (mode " << config::mode_name(mode.mode) << ")\n";
	} catch (const lapilli::http::ServerError& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 1;
	}
	if (federation_runtime) {
		try {
			const auto bound = federation_runtime->start();
			std::cerr << "concordia: federation listener on port " << bound << " (task distribution only)\n";
		} catch (const std::exception& error) {
			std::cerr << "concordia: " << error.what() << "\n";
			return 1;
		}
	}
	if (line_runtime) std::cerr << "concordia: line webhook relay on /hooks/line/:channel\n";
	server.stop_on_signals();
	reader.start();
	if (gen5_driver) gen5_driver->start();
	if (reminders) reminders->start();
	if (triage_runtime) triage_runtime->start();
	if (status_channel) status_channel->start();
	if (pr_full_sync) pr_full_sync->start();
	if (pr_reconcile) pr_reconcile->start();
	if (pr_queue_channel) pr_queue_channel->start();
	if (gateway) gateway->start();
	if (slack_runtime) {
		slack_runtime->start();
		if (slack_runtime->config().socket_mode) std::cerr << "concordia: slack socket mode on (/concordia stat / prs / help)\n";
	}
	server.run();
	if (slack_runtime) slack_runtime->stop();
	if (gateway) gateway->stop();
	if (interaction_lane) interaction_lane->stop();
	if (chat_relay_runtime) chat_relay_runtime->stop();
	if (status_channel) status_channel->stop();
	//取り込み・同期はキューのチャンネルを書き直させるので先に止める
	if (pr_full_sync) pr_full_sync->stop();
	if (pr_reconcile) pr_reconcile->stop();
	if (pr_queue_channel) pr_queue_channel->stop();
	if (reminders) reminders->stop();
	if (federation_runtime) federation_runtime->stop();
	if (line_runtime) line_runtime->stop();
	if (gen5_driver) gen5_driver->stop();
	reader.stop();
	lane.stop();
	//HTTP の糸を止めてから、棚卸しの見回りと一覧の読み直しを止める
	if (triage_runtime) triage_runtime->stop();
	overview_cache.stop();
	//カードを開きうる糸 (Hub の読み取り・HTTP) を止めてから、待っている知らせを送り終えて止める
	if (web_push_runtime) web_push_runtime->stop();
	return 0;
}
