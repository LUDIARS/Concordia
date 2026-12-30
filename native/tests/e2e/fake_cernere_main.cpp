// Domain: service-chain
// 通しの試験 (session_run_loop.mjs) の相手: 別のプロセスで動く偽の Cernere。本物の接続 (127.0.0.1 の wss) で答える。
//   concordia_fake_cernere <port> <folder> <worker>
// 管制とワーカーの使い捨ての鍵を作り、folder に control.pem・worker.pem として置く。用意ができたら、自分の鍵の指紋を 1 行で書く。
// 標準入力の 1 行で、管理者の操作をする: enroll <名前> <鍵の指紋> / revoke <名前> / grant <名前> <権限…> / worker <名前> (もう 1 台分。鍵は <名前>.pem)。1 つ済むたびに done と書く。閉じたら終わる。
#include "chain/fake_cernere.hpp"
#include "chain/run_relay_contract.hpp"
#include "chain/service_link.hpp"

#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void write(const std::filesystem::path& file, const std::string& text) {
	std::ofstream out(file, std::ios::binary);
	out << text;
	if (!out.flush()) throw std::runtime_error("cannot write " + file.filename().string());
}

} // namespace

int main(int argc, char** argv) {
	try {
		if (argc != 4) throw std::runtime_error("usage: concordia_fake_cernere <port> <folder> <worker>");
		const std::filesystem::path folder = argv[2];
		const std::string worker = argv[3];
		const auto control_key = concordia::test::new_key();
		const auto worker_key = concordia::test::new_key();
		concordia::test::FakeCernere cernere;
		cernere.remote_port = static_cast<std::uint16_t>(std::stoi(argv[1]));
		cernere.enroll(concordia::chain::kSelfService, control_key);
		cernere.enroll(worker, worker_key);
		cernere.allow(worker, concordia::chain::kSelfService);
		cernere.grant(worker, {concordia::chain::kRunRelayScope});
		write(folder / "control.pem", control_key);
		write(folder / "worker.pem", worker_key);
		cernere.open();
		std::cout << concordia::test::fingerprint(cernere.own_key) << std::endl;
		for (std::string line; std::getline(std::cin, line);) {
			std::istringstream words(line);
			std::string act;
			std::string service;
			words >> act >> service;
			const std::vector<std::string> rest(std::istream_iterator<std::string>(words), {});
			if (act == "enroll" && rest.size() == 1) cernere.enroll_key(service, rest[0]);
			else if (act == "grant") cernere.grant(service, rest);
			else if (act == "worker") {
				const auto key = concordia::test::new_key();
				write(folder / (service + ".pem"), key);
				cernere.enroll(service, key);
				cernere.allow(service, concordia::chain::kSelfService);
				cernere.grant(service, {concordia::chain::kRunRelayScope});
			}
			else if (act == "revoke") cernere.revoke(service);
			else throw std::runtime_error("unknown act: " + act);
			std::cout << "done" << std::endl;
		}
		return 0;
	} catch (const std::exception& error) {
		std::cerr << "concordia_fake_cernere: " << error.what() << "\n";
		return 1;
	}
}
