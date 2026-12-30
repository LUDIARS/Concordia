// Domain: http-interface
// concordia-mcp の中身。操作の一覧の read と write を MCP の道具として見せる (spec/feature/cc-interfaces.md)。
// 人の権限が要る操作は道具にしない。管理トークンは読まない。
// Thread-safety: fetch が thread-safe なら複数の糸から呼べる。
#pragma once
#include "interfaces/mcp_rpc.hpp"
#include "interfaces/remote.hpp"

#include <set>
#include <string>
#include <vector>

namespace concordia::interfaces {

struct McpOptions {
	std::set<std::string> groups;	//空なら全部
	bool read_only = false;
};
//--groups a,b・--read-only。誤りなら std::runtime_error
McpOptions parse_mcp_options(const std::vector<std::string>& args);

//allowed は鍵で使える操作の名前 (GET /v1/interfaces/self)。nullopt なら絞らない
McpService make_mcp_service(const RemoteConfig& config, Fetch fetch, const McpOptions& options, const std::optional<std::set<std::string>>& allowed);

//鍵で使える操作。鍵が無いときは nullopt。聞けなければ std::runtime_error
std::optional<std::set<std::string>> allowed_operations(const RemoteConfig& config, const Fetch& fetch);

} // namespace concordia::interfaces
