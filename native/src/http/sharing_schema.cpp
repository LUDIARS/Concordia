// Domain: http-interface
#include "http/sharing_schema.hpp"

#include "dictionary/inject_editor.hpp"
#include "dictionary/skills.hpp"
#include "http/admin_guard.hpp"
#include "http/sharing_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"

#include <algorithm>

namespace concordia::http::sharing {

using lapilli::http::ServerRequest;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 1024 * 1024;
constexpr std::size_t kContentLimit = 256 * 1024;	//配る中身 1 つの大きさ

zod::Type providers() { return zod::array(zod::enumeration({"claude-code", "codex-cli"}), 1, 2).optional(); }
zod::Type words(std::size_t length) { return zod::array(zod::string().min(1).max(length), std::nullopt, 50).optional(); }

const zod::Type& hook_schema() {
	static const zod::Type kSchema = zod::object({{"event", zod::string().regex([](std::string_view text) {
		return !text.empty() && text.size() <= 64 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); });
	})}, {"matcher", zod::string().min(1).max(200).optional()}, {"command", zod::string().min(1).max(8000)}, {"timeout_sec", zod::number().integer().min(1).max(600).optional()},
		{"providers", providers()}}).strict();
	return kSchema;
}

const zod::Type& tool_schema() {
	static const zod::Type kSchema = [] {
		const auto shape = [](const char* type, const zod::ObjectType::Shape& own) {
			return zod::Type(zod::object({{"type", zod::literal(type)}, {"owner", zod::string().max(200).optional()}, {"effect", zod::string().max(200).optional()},
				{"preparation", zod::string().max(2000).optional()}, {"install", zod::string().max(8000).optional()}, {"providers", providers()}}).extend(own).strict());
		};
		return zod::discriminated_union("type", {
			//env は要る環境変数の名前だけ。値は本人の PC で入れる
			{"mcp", shape("mcp", {{"transport", zod::enumeration({"stdio", "http"})}, {"command", zod::string().min(1).max(2000).optional()}, {"args", words(2000)},
				{"url", zod::string().url().optional()}, {"env", words(100)}})},
			{"command", shape("command", {{"usage", zod::string().min(1).max(2000)}})},
			{"script", shape("script", {{"language", zod::enumeration({"bash", "powershell", "node", "python"})}, {"body", zod::string().min(1).max(200000)},
				{"arguments", zod::array(zod::Type(zod::object({{"name", zod::string().min(1).max(100)}, {"required", zod::boolean()}}).strict()), std::nullopt, 50).optional()},
				{"permissions", words(200)}, {"project_codes", words(100)}})}})
			.refine([](const Json& tool) { return tool.at("type") != Json("mcp") || tool.contains(tool.at("transport") == Json("stdio") ? "command" : "url"); },
				"stdio needs command and http needs url", {"transport"});
	}();
	return kSchema;
}

const zod::Type& setting_schema() {
	static const zod::Type kSchema = zod::object({{"target", zod::enumeration({"claude-code", "codex-cli", "nexus"})}, {"values", zod::record(zod::unknown())}}).strict();
	return kSchema;
}

const zod::Type& template_schema() {
	static const zod::Type kSchema = zod::Type(zod::object({{"provider", zod::enumeration({"claude", "codex", "codex-sdk", "gemini", "agy", "grok", "gemma4-12"}).default_value("claude")},
		{"model_role", zod::enumeration({"opus", "sonnet", "haiku", "fable"}).nullable().default_value(nullptr)}, {"reasoning_effort", zod::string().min(1).max(32).nullable().default_value(nullptr)},
		{"prompt_template", zod::string().min(1).max(20000)},
		{"input_schema", zod::array(zod::object({{"name", zod::string().regex([](std::string_view text) {
			return !text.empty() && !(text[0] >= '0' && text[0] <= '9') &&
				std::all_of(text.begin(), text.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; });
		})}, {"type", zod::enumeration({"string", "number", "boolean"})}, {"required", zod::boolean()}, {"description", zod::string().optional()},
			{"default", zod::any_of({zod::string(), zod::number(), zod::boolean()}).optional()}})).default_value(Json::array())},
		{"category", zod::enumeration({"employee", "freelancer", "parttimer", "test-qa"}).default_value("employee")}, {"project", zod::string().max(200).nullable().default_value(nullptr)},
		{"emoji", zod::string().max(8).default_value("")}, {"call_only", zod::boolean().default_value(false)}, {"review_only", zod::boolean().default_value(false)}}).strict())
		.refine([](const Json& value) { return (value.at("provider") == Json("claude")) == !value.at("model_role").is_null(); },
			"claude needs model_role (opus, sonnet, haiku, fable), other providers take none", {"model_role"})
		.refine([](const Json& value) {
			std::vector<std::string> names;
			for (const auto& item : value.at("input_schema")) names.push_back(item.at("name").get<std::string>());
			return dictionary::unknown_template_variables(names, value.at("prompt_template").get<std::string>()).empty();
		}, "prompt_template uses a variable that input_schema does not declare", {"prompt_template"});
	return kSchema;
}

const zod::Type& content_schema(const std::string& kind) {
	static const zod::Type kSkill = zod::string().min(1).max(200000);
	static const zod::Type kInject = zod::string().min(1).max(dictionary::kInjectMaxBytes);
	if (kind == "hook") return hook_schema();
	if (kind == "tool") return tool_schema();
	if (kind == "setting") return setting_schema();
	if (kind == "template") return template_schema();
	return kind == "skill" ? kSkill : kInject;
}

} // namespace

bool is_share_name(std::string_view kind, std::string_view name) {
	const bool call = kind == "template";
	if (name.empty() || name.size() > (call ? 64u : 100u)) return false;
	const auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
	const auto digit = [](char c) { return c >= '0' && c <= '9'; };
	if (!lower(name[0]) && !(digit(name[0]) && !call)) return false;
	return std::all_of(name.begin(), name.end(), [&](char c) { return lower(c) || digit(c) || c == '-' || c == '_' || (c == '.' && !call); });
}

DraftInput read_draft(const ServerRequest& request, const std::string& kind, const std::string& name) {
	DraftInput out;
	const auto refuse = [&](lapilli::http::ServerResponse response) {
		out.rejection = std::move(response);
		return out;
	};
	const auto parsed = zod::object({{"title", zod::string().trim().min(1).max(200).optional()}, {"summary", zod::string().trim().max(2000).optional()},
		{"content", content_schema(kind)}, {"note", zod::string().trim().max(500).default_value("")}, {"expected_version", zod::number().integer().min(0).default_value(0)}})
		.strict().parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return refuse(parsed.invalid_body_response());
	const auto& body = *parsed.value;
	if (auto rejected = secret_rejection(body)) return refuse(std::move(*rejected));
	const bool json = dictionary::is_json_kind(kind);
	const auto content = json ? lapilli::json::stringify(body.at("content")) : body.at("content").get<std::string>();
	if (content.size() > kContentLimit) return refuse(json_response(400, Json{{"error", "content_too_large"}, {"max_bytes", kContentLimit}}));
	//スキルの題と説明は、書いていなければ frontmatter から
	const auto document = kind == "skill" ? dictionary::parse_skill_document(content, name) : dictionary::SkillDocument{name, {}};
	out.draft = {kind, name, body.value("title", document.name), body.value("summary", document.description), content};
	out.expected_version = body.at("expected_version").get<std::int64_t>();
	out.note = body.at("note").get<std::string>();
	return out;
}

StepInput read_step(const ServerRequest& request, bool with_version) {
	zod::ObjectType::Shape shape = {{"expected_version", zod::number().integer().min(1)}, {"note", zod::string().trim().max(500).default_value("")}};
	if (with_version) shape.emplace_back("version", zod::number().integer().min(1));
	const auto parsed = zod::object(std::move(shape)).strict().parse(zod::read_body(request, kBodyLimit));
	StepInput out;
	if (!parsed.ok()) {
		out.rejection = parsed.invalid_body_response();
		return out;
	}
	const auto& body = *parsed.value;
	if (auto rejected = secret_rejection(body)) out.rejection = std::move(rejected);
	out.expected_version = body.at("expected_version").get<std::int64_t>();
	out.version = body.value("version", std::int64_t{0});
	out.note = body.at("note").get<std::string>();
	return out;
}

} // namespace concordia::http::sharing
