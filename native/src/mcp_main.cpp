// Domain: http-interface
// concordia-mcp: Cc の操作を MCP の道具として見せる server の入口 (stdio。1 行に 1 通の JSON-RPC)。
// 標準出力は MCP だけが使う。知らせは標準エラーへ出す。
#include "interfaces/mcp.hpp"

#include <lapilli/http/client.hpp>

#include <exception>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
	using namespace concordia;
	try {
		const auto options = interfaces::parse_mcp_options(std::vector<std::string>(argv + 1, argv + argc));
		const auto config = interfaces::read_remote_config(config::ProcessEnv());
		const interfaces::Fetch fetch = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
		const auto service = interfaces::make_mcp_service(config, fetch, options, interfaces::allowed_operations(config, fetch));
		std::cerr << "[concordia-mcp] connected via stdio (" << service.tools.size() << " tools)\n";
		interfaces::serve_stdio([&](const std::string& line) { return interfaces::answer_line(service, line); });
		return 0;
	} catch (const std::exception& error) {
		std::cerr << "[concordia-mcp] fatal: " << error.what() << "\n";
		return 1;
	}
}
