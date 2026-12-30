// Domain: http-interface
// セットアップの案内・道具の一覧・整理の画面の口。説明は sharing_routes.hpp。
// TS 版は Cc の機械のファイルと道具を調べて答えていた。C++ 版は、組織の辞書にある物の一覧と中身だけを、同じ形で返す。
#include "dictionary/sharing.hpp"
#include "http/admin_guard.hpp"
#include "http/sharing_routes.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::http::sharing {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

struct Item {
	Json row;
	Json content;	//JSON の種類だけ
};
std::vector<Item> items_of(const SharingRouteDeps& deps, const char* kind) {
	dictionary::ListQuery query;
	query.kind = kind;
	query.with_content = true;
	std::vector<Item> out;
	for (auto& row : dictionary::list_shared(*deps.store, query)) {
		auto content = dictionary::is_json_kind(kind) ? lapilli::json::parse(row.at("content").get<std::string>()) : Json(nullptr);
		out.push_back({std::move(row), std::move(content)});
	}
	return out;
}

ServerResponse no_store(ServerResponse response) {
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

//空の文字列と null を区別しない読み方
std::string text_at(const Json& object, const char* key) {
	const auto it = object.find(key);
	return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string skill_path(const std::string& repo_path, bool codex, const std::string& name) {
	auto base = repo_path;
	std::replace(base.begin(), base.end(), '\\', '/');
	while (base.ends_with('/')) base.pop_back();
	const char* directory = !codex ? ".claude" : base.empty() ? ".codex" : ".agents";
	return (base.empty() ? "~" : base) + "/" + directory + "/skills/" + name + "/SKILL.md";
}

bool for_provider(const Json& content, const std::string& provider) {
	const auto it = content.find("providers");
	return it == content.end() || std::any_of(it->begin(), it->end(), [&](const Json& name) { return name == Json(provider); });
}

Json hook_settings(const std::vector<Item>& hooks, const std::string& provider) {
	Json out = Json::object();
	for (const auto& [row, content] : hooks) {
		if (!for_provider(content, provider)) continue;
		Json command{{"type", "command"}, {"command", content.at("command")}};
		if (content.contains("timeout_sec")) command["timeout"] = content.at("timeout_sec");
		Json entry = Json::object();
		if (content.contains("matcher")) entry["matcher"] = content.at("matcher");
		entry["hooks"] = Json::array({command});
		const auto event = content.at("event").get<std::string>();
		if (!out.contains(event)) out[event] = Json::array();
		out[event].push_back(std::move(entry));
	}
	return out;
}

Json reference(const Json& row) {
	return Json{{"name", row.at("name")}, {"title", row.at("title")}, {"summary", row.at("summary")}, {"version", row.at("version")}, {"sha256", row.at("sha256")},
		{"executable", row.at("executable") == 1}};
}

} // namespace

std::optional<ServerResponse> setup(const SharingRouteDeps& deps, const ServerRequest& request, const Parts& parts) {
	if (!parts.empty() || !is_read(request)) return std::nullopt;
	const auto provider = query_value(request, "provider").value_or("claude-code");
	const auto repo_path = query_value(request, "repo_path").value_or("");
	const auto repo_origin = query_value(request, "repo_origin");
	const bool codex = provider == "codex-cli";
	const bool supported = codex || provider == "claude-code";
	Json skills = Json::array();
	std::string skill_version = "0.0.0";
	for (const auto& item : items_of(deps, "skill")) {
		const auto name = item.row.at("name").get<std::string>();
		if (name == "concordia") skill_version = std::to_string(item.row.at("version").get<std::int64_t>());
		skills.push_back(Json{{"target_path", skill_path(repo_path, codex, name)}, {"content", item.row.at("content")}, {"name", name}, {"version", item.row.at("version")},
			{"sha256", item.row.at("sha256")}});
	}
	const auto hooks = items_of(deps, "hook");
	Json hook_items = Json::array();
	for (const auto& [row, content] : hooks) {
		if (for_provider(content, provider)) hook_items.push_back(reference(row));
	}
	Json tools = Json::array();
	for (const auto& [row, content] : items_of(deps, "tool")) {
		auto entry = reference(row);
		entry["content"] = content;
		tools.push_back(std::move(entry));
	}
	Json settings = Json::array();
	for (const auto& [row, content] : items_of(deps, "setting")) {
		auto entry = reference(row);
		entry["content"] = content;
		settings.push_back(std::move(entry));
	}
	auto base = deps.base_url;
	while (base.ends_with('/')) base.pop_back();
	return json_response(200, Json{{"service", "concordia"}, {"url", deps.base_url}, {"provider", provider},
		{"hook_support", supported ? "requires-client-hook-support" : "unsupported"},
		{"hook_notes", "Hooks, tools and settings run on your PC. Read each item before you install it; Concordia never installs anything by itself."},
		{"hook_settings_target", codex ? "<repo>/.codex/hooks.json" : "<repo>/.claude/settings.json"},
		{"hook_trust", codex ? "Review changed definitions with /hooks; setup does not grant hook trust" : "Follow the installed client's hook settings policy"},
		{"skill_version", skill_version}, {"tools", Json{{"catalog", base + "/v1/developer-tools/catalog"}, {"items", std::move(tools)}}},
		{"placement", repo_path.empty() ? "user-level" : "per-repo"},
		{"install", Json{{"skills", std::move(skills)}, {"settings_merge", Json{{"hooks", supported ? hook_settings(hooks, provider) : Json::object()}}},
			{"hooks", std::move(hook_items)}, {"settings", std::move(settings)},
			{"skill_snapshot", Json{{"submit_to", "/v1/skills/snapshot"}, {"payload_shape", Json{{"repo_origin", repo_origin ? Json(*repo_origin) : Json(nullptr)},
				{"repo_path", repo_path}, {"skill_name", "<skill name>"}, {"content", "<file content>"}, {"source", "setup"}}}}}}},
		{"instructions", "1) 組織の辞書にある物の一覧です。普段は本人の Nexus が GET /v1/nexus/dictionary で受け取り、本人が確かめてから入れます。\n"
						 "2) 手で入れるときは、install.skills の content を target_path に置き、install.settings_merge.hooks を今の設定を残したまま足します。\n"
						 "3) hooks・tools・settings は PC の中で動く物です。中身を読み、要る物だけを入れてください。"}});
}

std::optional<ServerResponse> developer_tools(const SharingRouteDeps& deps, const ServerRequest& request, const Parts& parts) {
	if (!is_read(request) || parts.empty()) return std::nullopt;
	const auto tools = [&](std::string_view type) {
		auto items = items_of(deps, "tool");
		std::erase_if(items, [&](const Item& item) { return item.content.at("type").get<std::string>() != type; });
		return items;
	};
	if (parts.size() == 1 && parts[0] == "catalog") {
		Json list = Json::array();
		for (const auto& [row, content] : tools("mcp")) {
			const auto name = row.at("name").get<std::string>();
			list.push_back(Json{{"operation", name}, {"owner", text_at(content, "owner")}, {"effect", text_at(content, "effect")}, {"transport", content.at("transport")},
				{"preparation", text_at(content, "preparation")}, {"mcp", name}, {"http", "GET /v1/dictionary/tool/" + name}, {"mcp_required", true}, {"version", row.at("version")},
				{"sha256", row.at("sha256")}});
		}
		return no_store(json_response(200, Json{{"version", 1}, {"location", "組織の辞書 (本人の Nexus が受け取り、本人が確かめてから入れる)"},
			{"mcp_connection", "caller-specific; listed capability does not prove client installation"}, {"tools", std::move(list)}, {"existing", Json::array()}}));
	}
	if (parts.size() == 1 && parts[0] == "commands") {
		Json list = Json::array();
		for (const auto& [row, content] : tools("command")) list.push_back(Json{{"name", row.at("name")}, {"usage", content.at("usage")}, {"description", row.at("summary")}});
		return no_store(json_response(200, Json{{"commands", std::move(list)}}));
	}
	if (parts[0] != "scripts" || parts.size() > 2) return std::nullopt;
	const auto projects = deps.projects ? deps.projects() : std::vector<std::pair<std::string, std::string>>{};
	if (parts.size() == 2) {
		if (parts[1] != "projects") return std::nullopt;
		Json list = Json::array();
		for (const auto& [code, project] : projects) list.push_back(Json{{"code", code}, {"project", project}});
		return no_store(json_response(200, Json{{"projects", std::move(list)}}));
	}
	const auto code = query_value(request, "code").value_or("");
	if (code.empty()) return no_store(error_response(400, "project_code_required"));
	if (std::none_of(projects.begin(), projects.end(), [&](const auto& entry) { return entry.first == code; })) return no_store(error_response(404, "project_code_not_found"));
	Json list = Json::array();
	for (const auto& [row, content] : tools("script")) {
		const auto only = content.value("project_codes", Json::array());
		if (!only.empty() && std::find(only.begin(), only.end(), Json(code)) == only.end()) continue;
		//verified は「この Cc が中身を確かめた」の意味。C++ 版は確かめないので常に false
		list.push_back(Json{{"version", 1}, {"id", row.at("name")}, {"description", row.at("summary")}, {"arguments", content.value("arguments", Json::array())},
			{"requiredPermissions", content.value("permissions", Json::array())}, {"digest", row.at("sha256")}, {"verified", false}});
	}
	return no_store(json_response(200, Json{{"code", code}, {"scripts", std::move(list)}}));
}

std::optional<ServerResponse> library(const SharingRouteDeps& deps, const ServerRequest& request, const Parts& parts) {
	if (!is_read(request) || parts.size() > 1) return std::nullopt;
	constexpr const char* kSource = "skill:dictionary";
	const auto source = query_value(request, "source").value_or("");
	if (parts.empty()) {
		Json blocks = Json::array();
		std::int64_t bytes = 0;
		for (const auto& item : items_of(deps, "skill")) {
			const auto name = item.row.at("name").get<std::string>();
			const auto content = item.row.at("content").get<std::string>();
			bytes += item.row.at("size_bytes").get<std::int64_t>();
			blocks.push_back(Json{{"id", std::string(kSource) + "::" + name}, {"sourceId", kSource}, {"kind", "skill"}, {"name", name}, {"title", item.row.at("title")},
				{"description", item.row.at("summary")}, {"relPath", name + "/SKILL.md"}, {"size_bytes", item.row.at("size_bytes")},
				{"line_count", std::count(content.begin(), content.end(), '\n') + 1}, {"mtime", item.row.at("created_at").get<std::int64_t>() / 1000}, {"flags", Json::object()}});
		}
		const auto count = blocks.size();
		Json sources = Json::array();
		if (source.empty() || source == kSource) {
			sources.push_back(Json{{"id", kSource}, {"kind", "skill"}, {"sourceKind", "global-skill"}, {"label", "組織の辞書のスキル"}, {"rootDir", "/v1/dictionary/skill"},
				{"blocks", std::move(blocks)}});
		}
		return json_response(200, Json{{"scannedAt", deps.clock.now_ms() / 1000}, {"sources", std::move(sources)},
			{"summary", Json{{"totalSources", 1}, {"totalBlocks", count}, {"totalBytes", bytes}, {"memoryBlocks", 0}, {"skillBlocks", count}}},
			{"findings", Json::array({Json{{"level", "info"}, {"code", "personal-library-in-nexus"},
				{"message", "Cc は各自の PC のメモリとスキルを読みません。整理は本人の Nexus で行い、ここには組織の辞書のスキルだけを出します。"}}})}});
	}
	if (parts[0] == "archived") {
		if (source.empty()) return error_response(400, "source query required");
		if (source != kSource) return error_response(404, "source not found");
		return json_response(200, Json{{"source", source}, {"archived", Json::array()}});
	}
	if (parts[0] != "content") return std::nullopt;
	const auto path = query_value(request, "path").value_or("");
	if (source.empty() || path.empty()) return error_response(400, "source and path required");
	if (source != kSource) return error_response(404, "source not found");
	constexpr std::string_view kFile = "/SKILL.md";
	const auto row = path.ends_with(kFile) ? dictionary::find_shared(*deps.store, "skill", path.substr(0, path.size() - kFile.size())) : std::nullopt;
	if (!row || row->at("removed") == 1) return error_response(404, "not found");
	return json_response(200, Json{{"path", path}, {"content", row->at("content")}, {"truncated", false}, {"size_bytes", row->at("size_bytes")}});
}

} // namespace concordia::http::sharing
