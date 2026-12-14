// Concordia (C++ 版) の入口。
// 動作モードを確かめ、Hub の設定を読み、HTTP の口と Hub の読み取りを始める。
// 本番の Concordia と入れ替える作業 (P10) は人の指示を待つ。ここでは起動の形だけを用意する。
#include "app/health.hpp"
#include "config/env.hpp"
#include "config/mode.hpp"
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"
#include "http/routes.hpp"
#include "hub/hub_board.hpp"
#include "hub/hub_card_sink.hpp"
#include "hub/hub_config.hpp"
#include "hub/hub_reader.hpp"
#include "hub/notify_throttle.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/http/server.hpp>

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
	if (const auto db_path = env.get("CONCORDIA_DB_PATH")) {
		try {
			lapilli::sqlite::OpenOptions db_options;
			//打ち間違いで空の DB を作らない。作ってよいときだけ CONCORDIA_DB_CREATE=1
			db_options.create = env.get("CONCORDIA_DB_CREATE") == std::optional<std::string>("1");
			db_options.wal = true;
			auto db = lapilli::sqlite::Database::open(*db_path, db_options);
			control_cards::ensure_schema(db);
			card_repo = std::make_unique<control_cards::ControlCardRepository>(std::move(db));
		} catch (const std::exception& error) {
			std::cerr << "concordia: database: " << error.what() << "\n";
			return 2;
		}
	} else {
		std::cerr << "concordia: CONCORDIA_DB_PATH is not set; hub cards are kept in memory only\n";
	}
	const auto log = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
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
	const http::Routes routes(std::move(deps));

	lapilli::http::ServerOptions options;
	options.host = host;
	options.port = static_cast<std::uint16_t>(port);
	lapilli::http::Server server(options, lapilli::http::synchronous(
		[&routes](const lapilli::http::ServerRequest& request) { return routes.handle(request); }));
	try {
		const auto bound = server.listen();
		std::cerr << "concordia: listening on " << host << ":" << bound << " (mode " << config::mode_name(mode.mode) << ")\n";
	} catch (const lapilli::http::ServerError& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 1;
	}
	server.stop_on_signals();
	reader.start();
	server.run();
	reader.stop();
	return 0;
}
