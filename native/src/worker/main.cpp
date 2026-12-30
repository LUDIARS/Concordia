// Domain: execution-worker
// concordia-worker: 各環境に置く子の Cc (spec/feature/execution-worker.md)。管制の Cc (concordia) とは別のプログラムで、管制に含めない。
//   concordia-worker            動かし続ける。設定は環境変数 (worker/config.hpp)
//  公開の道の初めの設定と復旧 (CONCORDIA_WORKER_IDENTITY_PATH)
//   concordia-worker setup [--new-key]   つなぎ先の案内を標準入力から 1 行読み、この機械の身元を作るか直す。公開鍵と指紋を書く
//   concordia-worker show       名前・管制・公開鍵・指紋を書く
//   concordia-worker check      管制に認められるか、WebSocket が通るかを確かめる。だめなら理由と終了コード 1
//   concordia-worker status     動いているワーカーの様子を 1 行の JSON で書く。居なければ終了コード 1
//   concordia-worker --version
// 開くのは、管制への外向きの接続と、同じ PC の中だけの口。Web の待受・画面・編集・承認・Bot・AI は持たない。
#include "chain/service_link.hpp"
#include "config/env.hpp"
#include "shared/iso_time.hpp"
#include "worker/config.hpp"
#include "worker/desk.hpp"
#include "worker/door.hpp"
#include "worker/gate_control.hpp"
#include "worker/identity.hpp"
#include "worker/relay_control.hpp"
#include "worker/reports.hpp"

#include <lapilli/json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

namespace {

using namespace concordia;

constexpr int kThreads = 8;	//管制の答えを待つ糸。口もこの数まで同時に受ける
constexpr std::chrono::milliseconds kStatusWithin{10000};
constexpr std::chrono::seconds kSocketWithin{20};
constexpr std::chrono::seconds kFirstDelivery{2};
constexpr std::chrono::seconds kLastDelivery{60};

volatile std::sig_atomic_t g_stop = 0;
extern "C" void on_signal(int) { g_stop = 1; }

void log(const std::string& line) { std::cerr << "concordia-worker: " + line + "\n"; }
int refuse(const std::string& reason) {
	log(reason);
	return 2;
}
std::string version_of(const config::Env& env) { return env.get("EXCUBITOR_SERVICE_VERSION").value_or("dev"); }

int print_status(const config::Env& env) {
	const auto endpoint = worker::read_endpoint(env);
	if (!endpoint) return refuse(endpoint.error());
	const auto stream = worker::connect(*endpoint);
	if (!stream) {
		log("動いているワーカーにつながらない");
		return 1;
	}
	const auto ask = lapilli::json::stringify(lapilli::Json{{"contract", worker::kDoorContract}, {"call", "status"}}) + "\n";
	const auto line = stream->write_all(ask, kStatusWithin) ? worker::read_line(*stream, std::size_t{1} << 20U, kStatusWithin) : std::nullopt;
	const auto answer = line ? lapilli::json::try_parse(*line) : std::nullopt;
	if (!answer || !answer->is_object() || answer->value("status", 0) != 200) {
		log("ワーカーが様子を答えない");
		return 1;
	}
	std::cout << answer->value("body", "") << std::endl;
	return 0;
}

void print_identity(const worker::Identity& identity) {
	const auto key = identity.key.public_key();
	std::cout << "ワーカー: " << identity.node << "\n管制: " << identity.control.base << "\n公開鍵の指紋: " << worker_gate::key_fingerprint(key) << "\n" << worker_gate::public_key_pem(key) << std::flush;
}

int set_up_here(const config::Env& env, bool new_key) {
	const auto path = worker::read_identity_path(env);
	if (!path) return refuse(path.error());
	std::cerr << "管制の画面に出る、つなぎ先の案内 (1 行) を貼って Enter:\n";
	std::string line;
	std::getline(std::cin, line);
	while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
	const auto identity = worker::set_up(*path, line, new_key);
	if (!identity) return refuse(identity.error());
	print_identity(*identity);
	std::cerr << "この公開鍵を Cernere に登録し、指紋を見比べてから、concordia-worker check で確かめてください。\n";
	return 0;
}

int check_here(const config::Env& env) {
	const auto path = worker::read_identity_path(env);
	const auto identity = path ? worker::read_identity_file(*path) : std::unexpected(path.error());
	if (!identity) return refuse(identity.error());
	worker::GateControl control(*identity, {.now_ms = shared::now_ms, .log = {}});
	if (const auto why = control.probe(); !why.empty()) {
		std::cout << "つながらない: " << why << std::endl;
		return 1;
	}
	for (const auto until = std::chrono::steady_clock::now() + kSocketWithin; control.route() != "wss" && std::chrono::steady_clock::now() < until;) std::this_thread::sleep_for(std::chrono::milliseconds(100));
	std::cout << identity->node << " は管制に認められた。" << (control.route() == "wss" ? "WebSocket も通る" : "WebSocket は通らないので、短い問い合わせで動く") << std::endl;
	return 0;
}

//預かった結果を届ける糸。届かなければ間を空ける
class Delivery {
public:
	explicit Delivery(worker::Desk& desk) : thread_([this, &desk](const std::stop_token& stop) {
		auto pause = kFirstDelivery;
		while (!stop.stop_requested()) {
			pause = desk.deliver() ? kFirstDelivery : std::min(pause * 2, kLastDelivery);
			std::unique_lock lock(mutex_);
			wake_.wait_for(lock, stop, pause, [] { return false; });
		}
	}) {}

private:
	std::mutex mutex_;
	std::condition_variable_any wake_;
	std::jthread thread_;	//最後に作り、最初に止める
};

int run(const config::Env& env) {
	auto config = worker::read_config(env, config::take_secret_env);
	if (!config) return refuse(config.error());
	const auto store = worker::Store::open(config->state_path, shared::now_ms);
	const auto settings_hash = config->settings_hash();
	if (!store->adopt(config->name, settings_hash)) return refuse("CONCORDIA_WORKER_STATE_PATH の控えは、別のワーカーの物");
	const auto listener = worker::listen(config->endpoint);
	std::shared_ptr<chain::ServiceLink> link;	//Tailscale の道と、同じ PC のサービスを読む時に使う
	std::unique_ptr<worker::Control> control;
	if (auto* identity = std::get_if<worker::Identity>(&config->route)) {
		if (config->local_link) {
			auto started = chain::ServiceLink::start(*config->local_link, log);
			if (!started) return refuse(started.error());
			link = std::move(*started);
		}
		control = std::make_unique<worker::GateControl>(std::move(*identity), worker::GateControl::Options{.now_ms = shared::now_ms, .log = log});
	} else {
		const auto& tailnet = std::get<worker::Config::Tailnet>(config->route);
		auto started = chain::ServiceLink::start(tailnet.link, log);
		if (!started) return refuse(started.error());
		link = std::move(*started);
		control = std::make_unique<worker::RelayControl>(link, tailnet.control);
	}
	worker::Capabilities capabilities(shared::now_ms);
	worker::Desk desk({.control = control.get(), .store = store.get(), .capabilities = &capabilities, .exchange_credential = std::move(config->exchange_credential), .worker = config->name, .version = version_of(env), .log = log});
	std::unique_ptr<worker::Reports> reports;	//接続を先に閉じると、待っている読み取りがすぐ終わる
	if (config->report_state) {
		reports = std::make_unique<worker::Reports>(worker::Reports::Options{
			.self = {.control = control.get(), .store = store.get(), .capabilities = &capabilities, .worker = config->name, .version = version_of(env), .settings_hash = settings_hash, .now_ms = shared::now_ms},
			.revisor = config->report_revisor ? worker::revisor_reader(link) : worker::AskRevisor{},
			.log = log});
	}
	log(config->name + " is ready");
	{
		const Delivery delivery(desk);
		const std::jthread watcher([&listener](const std::stop_token& stop) {
			while (g_stop == 0 && !stop.stop_requested()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
			listener->stop();
		});
		worker::serve(*listener, kThreads, [&desk](const std::string& line) {
			const auto ask = lapilli::json::try_parse(line);
			auto answer = desk.answer(ask ? *ask : lapilli::Json());
			return lapilli::json::stringify(lapilli::Json{{"status", answer.status}, {"body", std::move(answer.body)}});
		});
	}
	if (link) link->stop();
	if (g_stop != 0) return 0;
	log("the endpoint cannot be kept open");
	return 1;
}

} // namespace

int main(int argc, char** argv) {
	const std::string_view command = argc > 1 ? argv[1] : "";
	const config::ProcessEnv env;
	try {
		const bool new_key = argc == 3 && command == "setup" && std::string_view(argv[2]) == "--new-key";
		const bool known = argc == 1 || (argc == 2 && (command == "setup" || command == "show" || command == "check" || command == "status" || command == "--version")) || new_key;
		if (!known) return refuse("usage: concordia-worker [setup [--new-key] | show | check | status | --version]");
		if (command == "--version") {
			std::cout << "concordia-worker " << version_of(env) << "\n";
			return 0;
		}
		if (command == "status") return print_status(env);
		if (command == "setup") return set_up_here(env, new_key);
		if (command == "check") return check_here(env);
		if (command == "show") {
			const auto path = worker::read_identity_path(env);
			const auto identity = path ? worker::read_identity_file(*path) : std::unexpected(path.error());
			if (!identity) return refuse(identity.error());
			print_identity(*identity);
			return 0;
		}
		std::signal(SIGINT, on_signal);
		std::signal(SIGTERM, on_signal);
#ifdef SIGPIPE
		std::signal(SIGPIPE, SIG_IGN);
#endif
		return run(env);
	} catch (const std::exception& error) {
		log(error.what());
		return 1;
	}
}
