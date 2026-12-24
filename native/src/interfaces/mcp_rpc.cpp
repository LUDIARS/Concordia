// Domain: http-interface
#include "interfaces/mcp_rpc.hpp"

#include <algorithm>
#include <array>
#include <iostream>

namespace concordia::interfaces {

namespace {

constexpr std::array<const char*, 5> kProtocolVersions = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05", "2024-10-07"};
constexpr int kMethodNotFound = -32601;
constexpr int kInternalError = -32603;

struct RpcError {
	int code;
	std::string message;
};

Json initialized(const McpService& service, const Json& params) {
	const auto wanted = params.is_object() ? params.value("protocolVersion", Json(nullptr)) : Json(nullptr);
	const auto known = std::find_if(kProtocolVersions.begin(), kProtocolVersions.end(), [&](const char* version) { return wanted == version; });
	return Json{{"protocolVersion", known == kProtocolVersions.end() ? kProtocolVersions.front() : *known}, {"capabilities", Json{{"tools", Json{{"listChanged", true}}}}},
		{"serverInfo", Json{{"name", service.name}, {"version", "0.1.0"}}}};
}

Json list_tools(const McpService& service) {
	Json out = Json::array();
	for (const auto& tool : service.tools) {
		Json item{{"name", tool.name}, {"description", tool.description}, {"inputSchema", input_schema(tool.fields)}};
		if (tool.annotations) item["annotations"] = *tool.annotations;
		item["execution"] = Json{{"taskSupport", "forbidden"}};
		out.push_back(std::move(item));
	}
	return Json{{"tools", out}};
}

Json call_tool(const McpService& service, const Json& params) {
	if (!params.is_object() || !params.contains("name") || !params.at("name").is_string()) throw RpcError{kInternalError, "tools/call needs params.name"};
	const auto name = params.at("name").get<std::string>();
	const auto tool = std::find_if(service.tools.begin(), service.tools.end(), [&](const McpTool& candidate) { return candidate.name == name; });
	if (tool == service.tools.end()) return text_result("MCP error -32602: Tool " + name + " not found", true);
	std::string error;
	const auto input = checked_input(tool->fields, params.contains("arguments") ? &params.at("arguments") : nullptr, error);
	if (!input) return text_result("MCP error -32602: Input validation error: Invalid arguments for tool " + name + ": " + error, true);
	return service.call(*tool, *input);
}

} // namespace

Json text_result(const std::string& body, bool error) {
	Json out{{"content", Json::array({Json{{"type", "text"}, {"text", body}}})}};
	if (error) out["isError"] = true;
	return out;
}

std::optional<std::string> answer_line(const McpService& service, const std::string& line) {
	const auto message = lapilli::json::try_parse(line);
	if (!message || !message->is_object() || !message->contains("method") || !message->at("method").is_string() || !message->contains("id")) return std::nullopt;
	const auto& id = message->at("id");
	if (!id.is_string() && !id.is_number_integer()) return std::nullopt;
	const auto method = message->at("method").get<std::string>();
	const auto params = message->value("params", Json(nullptr));
	try {
		Json result;
		if (method == "initialize") result = initialized(service, params);
		else if (method == "ping") result = Json::object();
		else if (method == "tools/list") result = list_tools(service);
		else if (method == "tools/call") result = call_tool(service, params);
		else throw RpcError{kMethodNotFound, "Method not found"};
		return lapilli::json::stringify(Json{{"result", result}, {"jsonrpc", "2.0"}, {"id", id}});
	} catch (const RpcError& error) {
		return lapilli::json::stringify(Json{{"jsonrpc", "2.0"}, {"id", id}, {"error", Json{{"code", error.code}, {"message", error.message}}}});
	}
}

void serve_stdio(const std::function<std::optional<std::string>(const std::string&)>& answer) {
	std::string line;
	while (std::getline(std::cin, line)) {
		if (const auto text = answer(line)) std::cout << *text << "\n" << std::flush;
	}
}

} // namespace concordia::interfaces
