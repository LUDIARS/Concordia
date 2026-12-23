#include "unity_hub/config.hpp"

#include "http/zod_schema.hpp"
#include "org/store.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace concordia::unity_hub {

namespace {

namespace zod = http::zod;
using org::text_of;

constexpr const char* kFile = "concordia.config.json";
constexpr const char* kSection = "glabUnityHub";

bool is_credential_key(std::string_view text) { return is_code(text) && text.find('.') == std::string_view::npos; }

bool is_country_code(std::string_view text) {
	return text.size() == 2 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); });
}

const zod::Type& schema() {
	static const auto type = [] {
		const auto snowflake = zod::string().regex(is_discord_id);
		const auto repo = zod::string().regex(is_repo_name);
		const auto code = zod::string().min(1).max(64).regex(is_code);
		const auto name = zod::string().min(1).max(120);
		const auto pf_project = zod::string().min(1).max(64);
		const auto property = zod::string().min(1).nullable().default_value(nullptr);
		const auto board = zod::object({{"id", zod::string().min(1).max(64)}, {"name", name}, {"dataSourceId", zod::string().min(8).max(64)},
			{"credentialKey", zod::string().min(1).max(64).regex(is_credential_key)},
			{"properties", zod::object({{"title", zod::string().min(1)}, {"status", zod::string().min(1)},
											{"statusType", zod::enumeration({"status", "select"}).default_value("status")}, {"assignees", property}, {"due", property}})
							   .strict()}}).strict();
		const auto project = zod::object({{"code", code}, {"name", name.optional()}, {"repoPath", zod::string().min(1).optional()},
			{"breviariumProject", code.optional()}, {"actioProject", code.optional()}, {"praeformaProjectId", pf_project.optional()}}).strict();
		const auto spec = zod::object({{"repo", repo}, {"project", code}, {"praeformaProjectId", pf_project}}).strict();
		const auto list = [](zod::Type item, std::size_t max) { return zod::array(std::move(item), std::nullopt, max).default_value(Json::array()); };
		return zod::Type(zod::object({{"guildId", snowflake.optional()}, {"port", zod::number().integer().min(1).max(65535).optional()},
			{"publicHostname", zod::string().min(1).max(253).optional()}, {"allowedCountries", zod::array(zod::string().regex(is_country_code)).optional()},
			{"geoPolicy", zod::enumeration({"monitor", "block"}).optional()}, {"notifyUserId", snowflake.optional()}, {"bugReportChannelId", snowflake.optional()},
			{"notionBoards", list(board, 20)}, {"melpomeneRepos", list(repo, 50)}, {"specRepos", list(spec, 50)}, {"projects", list(project, 50)},
			{"actioUsers", zod::record(zod::string().min(1).max(128)).default_value(Json::object())}, {"actioWebUrl", zod::string().url().optional()},
			{"praeformaWebUrl", zod::string().url().optional()}}).strict());
	}();
	return type;
}

[[noreturn]] void broken(const std::string& problem) { throw std::invalid_argument(std::string(kFile) + ": " + kSection + "." + problem); }

NotionBoard board_of(const Json& row) {
	const auto& properties = row.at("properties");
	return {row.at("id").get<std::string>(), row.at("name").get<std::string>(), row.at("dataSourceId").get<std::string>(), row.at("credentialKey").get<std::string>(),
		properties.at("title").get<std::string>(), properties.at("status").get<std::string>(), properties.at("statusType").get<std::string>(),
		text_of(properties, "assignees"), text_of(properties, "due")};
}

std::optional<std::uint16_t> port_of(const std::optional<std::string>& text) {
	std::uint16_t port = 0;
	if (!text) return std::nullopt;
	const auto [end, ec] = std::from_chars(text->data(), text->data() + text->size(), port);
	return ec == std::errc() && end == text->data() + text->size() && port > 0 ? std::optional(port) : std::nullopt;
}

std::filesystem::path path_of(const std::string& utf8) { return std::u8string(utf8.begin(), utf8.end()); }

} // namespace

HubConfig resolve_config(const Json& section, const config::Env& env, const std::filesystem::path& directory) {
	Json readable = section.is_null() ? Json::object() : section;
	if (section.is_object()) {
		readable = Json::object();
		for (const auto& [key, value] : section.items()) {
			if (!key.starts_with('$')) readable[key] = value;
		}
	}
	const auto parsed = schema().parse(readable);
	if (!parsed.ok()) broken(first_issue(parsed.issues, "(root)"));
	const auto& file = *parsed.value;

	HubConfig out;
	const auto guild = env.get("GLAB_UNITY_HUB_GUILD_ID");
	out.guild_id = guild && is_discord_id(*guild) ? guild : text_of(file, "guildId");
	out.port = port_of(env.get("GLAB_UNITY_HUB_PORT"));
	if (!out.port && file.contains("port")) out.port = file.at("port").get<std::uint16_t>();
	std::string countries;
	for (const auto& code : file.value("allowedCountries", Json::array())) countries += code.get<std::string>() + ",";
	out.allowed_countries = parse_allowed_countries(env.get("GLAB_UNITY_HUB_ALLOWED_COUNTRIES").value_or(countries));
	out.geo_policy = parse_geo_policy(env.get("GLAB_UNITY_HUB_GEO_POLICY").value_or(text_of(file, "geoPolicy").value_or("")));
	out.notify_user_id = text_of(file, "notifyUserId");
	out.bug_report_channel_id = text_of(file, "bugReportChannelId");
	for (const auto& row : file.at("notionBoards")) out.boards.push_back(board_of(row));
	out.report_repos = file.at("melpomeneRepos").get<std::vector<std::string>>();
	for (const auto& row : file.at("specRepos")) {
		out.spec_repos.push_back({row.at("repo").get<std::string>(), row.at("project").get<std::string>(), row.at("praeformaProjectId").get<std::string>()});
	}
	for (const auto& row : file.at("projects")) {
		const auto code = row.at("code").get<std::string>();
		out.projects.push_back({code, text_of(row, "breviariumProject").value_or(code), text_of(row, "actioProject").value_or(code)});
	}
	for (const auto& [discord, actio] : file.at("actioUsers").items()) {
		if (!is_discord_id(discord)) broken("actioUsers." + discord + ": Invalid");
		out.actio_users[discord] = actio.get<std::string>();
	}
	out.actio_web_url = text_of(file, "actioWebUrl");
	out.praeforma_web_url = text_of(file, "praeformaWebUrl");
	if (const auto path = env.get("GLAB_UNITY_HUB_DB_PATH")) {
		out.db_path = path_of(*path);
	} else {
		//本体の DB の隣
		const auto main_db = env.get("CONCORDIA_DB_PATH");
		out.db_path = (main_db ? path_of(*main_db).parent_path() : directory) / "glab-unity-hub.sqlite";
	}
	return out;
}

HubConfig load_config(const config::Env& env, const std::filesystem::path& directory) {
	const auto path = directory / kFile;
	std::error_code ec;
	if (!std::filesystem::exists(path, ec)) return resolve_config(Json::object(), env, directory);
	std::ifstream in(path, std::ios::binary);
	const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	const auto parsed = lapilli::json::try_parse(text);
	if (!in || !parsed) throw std::invalid_argument(std::string(kFile) + " is not readable JSON");
	return resolve_config(parsed->is_object() ? parsed->value(kSection, Json::object()) : Json::object(), env, directory);
}

} // namespace concordia::unity_hub
