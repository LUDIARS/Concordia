// Domain: http-interface
#include "interfaces/mcp.hpp"

#include <algorithm>
#include <stdexcept>

namespace concordia::interfaces {

McpOptions parse_mcp_options(const std::vector<std::string>& args) {
	McpOptions out;
	const auto known = groups();
	for (std::size_t i = 0; i < args.size(); ++i) {
		if (args[i] == "--read-only") {
			out.read_only = true;
		} else if (args[i] == "--groups" && i + 1 < args.size()) {
			const auto& list = args[++i];
			std::size_t start = 0;
			while (start <= list.size()) {
				const auto end = std::min(list.find(',', start), list.size());
				const auto name = list.substr(start, end - start);
				if (std::find(known.begin(), known.end(), name) == known.end()) throw std::runtime_error("unknown group: " + name);
				out.groups.insert(name);
				start = end + 1;
			}
		} else {
			throw std::runtime_error("unknown option: " + args[i]);
		}
	}
	return out;
}

McpService make_mcp_service(const RemoteConfig& config, Fetch fetch, const McpOptions& options, const std::optional<std::set<std::string>>& allowed) {
	McpService out;
	out.name = "concordia";
	for (const auto& operation : catalog()) {
		if (operation.level == Level::Human || !operation.web_only.empty()) continue;
		if (options.read_only && operation.level != Level::Read) continue;
		if (!options.groups.empty() && !options.groups.contains(operation.group)) continue;
		if (allowed && !allowed->contains(operation.name())) continue;
		out.tools.push_back({operation.tool_name(), operation.summary, operation.fields(), Json{{"readOnlyHint", operation.level == Level::Read}, {"destructiveHint", false}, {"openWorldHint", false}}});
	}
	out.call = [config, fetch = std::move(fetch)](const McpTool& tool, const Json& input) {
		const auto operation = std::find_if(catalog().begin(), catalog().end(), [&](const Operation& candidate) { return candidate.tool_name() == tool.name; });
		const auto answer = send(config, fetch, call_of(*operation, input));
		if (answer.ok) return text_result(lapilli::json::stringify(answer.body, 2), false);
		if (answer.unknown) {
			return text_result("result unknown: the operation may still be running or may have finished. Do not send it again; check with the list or get tools first. " +
				lapilli::json::stringify(answer.body), true);
		}
		return text_result("concordia call failed (" + std::to_string(answer.status) + "): " + lapilli::json::stringify(answer.body), true);
	};
	return out;
}

std::optional<std::set<std::string>> allowed_operations(const RemoteConfig& config, const Fetch& fetch) {
	if (config.client_token.empty() && config.assistant_token.empty()) return std::nullopt;
	const auto answer = send(config, fetch, {"GET", "/v1/interfaces/self", std::nullopt});
	if (!answer.ok || !answer.body.is_object() || !answer.body.contains("operations")) {
		throw std::runtime_error("cannot read the grants of the token (" + std::to_string(answer.status) + "): " + lapilli::json::stringify(answer.body));
	}
	std::set<std::string> out;
	for (const auto& name : answer.body.at("operations")) out.insert(name.get<std::string>());
	return out;
}

} // namespace concordia::interfaces
