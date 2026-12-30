// Domain: execution-worker
// concordia-worker: 各環境に置く子の Cc (spec/feature/execution-worker.md)。管制の Cc (concordia) とは別のプログラムで、管制に含めない。
//   concordia-worker            動かし続ける。設定は環境変数 (worker/config.hpp)
//   concordia-worker status     動いているワーカーの様子を 1 行の JSON で書く。居なければ終了コード 1
//   concordia-worker --version
// 開くのは、管制への外向きの接続と、同じ PC の中だけの口。Web の待受・画面・編集・承認・Bot・AI は持たない。
#include "chain/service_link.hpp"
#include "config/env.hpp"
#include "shared/iso_time.hpp"
#include "worker/config.hpp"
#include "worker/desk.hpp"
#include "worker/door.hpp"
#include "worker/relay_control.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

using namespace concordia;

constexpr int kThreads = 8;	//管制の答えを待つ糸。口もこの数まで同時に受ける
constexpr std::chrono::milliseconds kStatusWithin{10000};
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
	if (!store->adopt(config->link.own_service, config->settings_hash())) return refuse("CONCORDIA_WORKER_STATE_PATH の控えは、別のワーカーの物");
	const auto listener = worker::listen(config->endpoint);
	auto started = chain::ServiceLink::start(config->link, log);
	if (!started) return refuse(started.error());
	const std::shared_ptr<chain::ServiceLink> link = std::move(*started);
	worker::RelayControl control(link, config->control);
	worker::Desk desk({.control = &control, .store = store.get(), .exchange_credential = std::move(config->exchange_credential), .worker = config->link.own_service, .version = version_of(env), .log = log});
	log(config->link.own_service + " is ready");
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
	link->stop();
	if (g_stop != 0) return 0;
	log("the endpoint cannot be kept open");
	return 1;
}

} // namespace

int main(int argc, char** argv) {
	const std::string_view command = argc > 1 ? argv[1] : "";
	const config::ProcessEnv env;
	try {
		if (argc > 2 || (argc == 2 && command != "status" && command != "--version")) return refuse("usage: concordia-worker [status | --version]");
		if (command == "--version") {
			std::cout << "concordia-worker " << version_of(env) << "\n";
			return 0;
		}
		if (command == "status") return print_status(env);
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
