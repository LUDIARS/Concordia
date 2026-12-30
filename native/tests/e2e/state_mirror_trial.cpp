// Domain: state-mirror
// 本物の Revisor と、送る側・受ける側を通しで動かす試験 (state_mirror_revisor.mjs) の片側。
// 子と管制の接続は無く、封筒はこのプロセスの中で渡す。Revisor への要求は 1 行の JSON で出し、答えを 1 行で受ける。
//   入力: { "do": "step" | "view" | "restart-worker" | "restart-control" | "lose" } か、出した要求への答え { body } | { code } | { lost }
//   出力: { "call": { operation, params } } か、頼まれたことの答え
#include "shared/iso_time.hpp"
#include "state_mirror/mirror.hpp"
#include "state_mirror/revisor_reporter.hpp"

#include <lapilli/crypto.hpp>

#include <array>
#include <iostream>
#include <memory>
#include <string>

using lapilli::json::Json;
namespace mirror = concordia::state_mirror;

namespace {

void say(const Json& line) { std::cout << line.dump() << std::endl; }
Json hear() {
	std::string line;
	if (!std::getline(std::cin, line)) throw std::runtime_error("the input ended");
	return Json::parse(line);
}

constexpr std::array<const char*, 6> kSteps{"sent", "quiet", "source-away", "control-away", "resync", "refused"};

} // namespace

int main(int argc, char** argv) {
	if (argc != 2) return 2;
	try {
		const mirror::Sender sender{"env-trial", "concordia_worker_trial", 1};
		std::unique_ptr<mirror::Mirror> control;
		std::unique_ptr<mirror::RevisorReporter> worker;
		bool lose = false;	//次の封筒の答えを落とす
		int envelopes = 0;
		const auto start_control = [&] {
			lapilli::sqlite::OpenOptions options;
			options.create = true;
			control = std::make_unique<mirror::Mirror>(lapilli::sqlite::Database::open(argv[1], options), concordia::shared::now_ms);
		};
		const auto start_worker = [&] {
			worker = std::make_unique<mirror::RevisorReporter>(mirror::RevisorReporter::Identity{sender.environment_id, sender.worker_id, sender.generation},
				mirror::RevisorReporter::Ports{[](std::uint16_t operation, const Json& params) -> std::expected<Json, std::string> {
												   say(Json{{"call", Json{{"operation", operation}, {"params", params}}}});
												   const auto answer = hear();
												   if (answer.contains("body")) return answer.at("body");
												   return std::unexpected(answer.dump());
											   },
					[&](const std::string& envelope) -> std::expected<Json, std::string> {
						++envelopes;
						auto answer = control->receive(sender, envelope);
						if (std::exchange(lose, false)) return std::unexpected("lost");
						return answer;
					},
					concordia::shared::now_ms, [] { return lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(16)); }});
		};
		start_control();
		start_worker();
		for (std::string line; std::getline(std::cin, line);) {
			const auto asked = Json::parse(line).at("do").get<std::string>();
			if (asked == "step") {
				const auto step = worker->step();
				say(Json{{"step", kSteps.at(static_cast<std::size_t>(step))}, {"reason", worker->reason()}, {"envelopes", envelopes}});
				continue;
			}
			if (asked == "restart-worker") start_worker();
			if (asked == "restart-control") start_control();
			if (asked == "lose") lose = true;
			say(control->view());
		}
		return 0;
	} catch (const std::exception& error) {
		std::cerr << "state mirror trial: " << error.what() << "\n";
		return 1;
	}
}
