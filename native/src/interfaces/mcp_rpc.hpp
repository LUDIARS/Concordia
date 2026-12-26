// Domain: http-interface
// MCP の server の受け答え (stdio。1 行に 1 通の JSON-RPC)。道具の中身は呼ぶ側が渡す。
// 形は @modelcontextprotocol/sdk 1.30.0 の受け答えの写し (計画の決定 66)。
// Thread-safety: 状態を持たない。渡された call が thread-safe なら複数の糸から呼べる。
#pragma once
#include "interfaces/fields.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::interfaces {

struct McpTool {
	std::string name;
	std::string description;
	std::vector<Field> fields;
	std::optional<Json> annotations;	//readOnlyHint など
};

struct McpService {
	std::string name;	//serverInfo.name
	std::vector<McpTool> tools;
	//検査を通った入力で道具を動かし、結果 (text_result) を返す
	std::function<Json(const McpTool& tool, const Json& input)> call;
};

Json text_result(const std::string& body, bool error);

//1 行に答える。知らせ・答え・読めない行には nullopt
std::optional<std::string> answer_line(const McpService& service, const std::string& line);

//標準入力が閉じるまで答える (標準出力は MCP だけが使う)
void serve_stdio(const std::function<std::optional<std::string>(const std::string&)>& answer);

} // namespace concordia::interfaces
