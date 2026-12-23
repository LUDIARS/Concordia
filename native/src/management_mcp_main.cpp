// concordia-management-mcp: dots の PC で動く CDGD のマネジメントの MCP server の入口 (stdio。1 行に 1 通の JSON-RPC)。
// 標準出力は MCP だけが使う。知らせは標準エラーへ出す。
#include "management/mcp_server.hpp"

#include <exception>
#include <iostream>
#include <string>

int main() {
	try {
		const concordia::management::McpServer server(concordia::management::read_mcp_config(concordia::config::ProcessEnv()));
		std::cerr << "[concordia-management-mcp] connected via stdio\n";
		std::string line;
		while (std::getline(std::cin, line)) {
			if (const auto answer = server.handle(line)) std::cout << *answer << "\n" << std::flush;
		}
		return 0;
	} catch (const std::exception& error) {
		std::cerr << "[concordia-management-mcp] fatal: " << error.what() << "\n";
		return 1;
	}
}
