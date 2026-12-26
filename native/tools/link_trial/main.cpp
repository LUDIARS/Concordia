// Domain: service-chain
// 使い方: concordia-link-trial <設定の JSON> check          試しを始める前と、片付けた後に、port とフォルダが空いているかを見る
//         concordia-link-trial <設定の JSON> [1〜6 …]     その確かめだけを行う。番号が無ければ 1 から 6 まで全部
// 終わりの番号: 0 = 全部合格、1 = 不合格がある、2 = 使い方か設定が違う。
#include "trial.hpp"

#include <lapilli/http/client.hpp>

#include <exception>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

namespace trial = concordia::link_trial;

int use() {
	std::cerr << "使い方: concordia-link-trial <設定の JSON> [check | 1 2 3 4 5 6]\n";
	return 2;
}

int check(const trial::Settings& settings, const concordia::chain::HttpFetch& http) {
	const auto found = trial::overlaps(settings, http);
	for (const auto& line : found) std::cout << "[不合格] " << line << "\n";
	if (found.empty()) std::cout << "[合格]   試しで使う " << settings.ports.size() << " つの port と " << settings.folders.size() << " つのフォルダは、どれも空いている\n";
	return found.empty() ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
	SetConsoleOutputCP(CP_UTF8);
#endif
	const std::vector<std::string> args(argv + 1, argv + argc);
	if (args.empty()) return use();
	const bool only_check = args.size() == 2 && args[1] == "check";
	std::vector<int> steps;
	for (std::size_t i = 1; i < args.size() && !only_check; ++i) {
		if (args[i].size() != 1 || args[i][0] < '1' || args[i][0] > '6') return use();
		steps.push_back(args[i][0] - '0');
	}
	const auto settings = trial::read_settings(argv[1], only_check ? trial::Reading::places : trial::Reading::all);
	if (!settings) {
		std::cerr << "設定: " << settings.error() << "\n";
		return 2;
	}
	trial::Ports ports;
	ports.http = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
	std::mutex writing;	//通信の糸も書く
	ports.say = [&writing](const std::string& line) {
		const std::lock_guard lock(writing);
		std::cout << line << std::endl;
	};
	ports.ask = [&ports](const std::string& what) {
		ports.say(">>>    " + what + "。終わったら Enter を押す");
		std::string line;
		return static_cast<bool>(std::getline(std::cin, line));
	};
	try {
		return only_check ? check(*settings, ports.http) : trial::run(*settings, ports, steps) ? 0 : 1;
	} catch (const std::exception& error) {
		std::cerr << "始められない: " << error.what() << "\n";
		return 1;
	}
}
