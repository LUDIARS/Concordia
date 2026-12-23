// CDGD のマネジメントの MCP server (stdio)。dots の PC で動き、Cc の口を 7 つの道具として見せる
// (TS 版 src/mcp/management-server.ts と @modelcontextprotocol/sdk 1.30.0 の受け答え。計画の決定 66、P9)。
// サービスへの書き込み・受入・承認の道具は持たない (CC-MGMT-INV-01)。トークンはヘッダーにだけ載せ、答えとログには出さない。
// Thread-safety: 1 本の糸で使う
#pragma once
#include "config/env.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace concordia::management {

struct McpConfig {
	std::string base_url;
	std::string token;	//任務のトークン
	std::optional<std::pair<std::string, std::string>> access;	//Cloudflare Access のサービストークン (ID と秘密)
};
//足りない・片方だけなら std::runtime_error
McpConfig read_mcp_config(const config::Env& env);

class McpServer {
public:
	using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
	explicit McpServer(McpConfig config, Fetch fetch = lapilli::http::fetch) : config_(std::move(config)), fetch_(std::move(fetch)) {}

	//1 行の JSON-RPC に答える。知らせ・答え・読めない行には nullopt
	std::optional<std::string> handle(const std::string& line) const;

private:
	lapilli::Json call_tool(const lapilli::Json& params) const;
	lapilli::Json request(const std::string& method, const std::string& path, const std::optional<lapilli::Json>& body) const;

	McpConfig config_;
	Fetch fetch_;
};

} // namespace concordia::management
