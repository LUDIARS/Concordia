#include "http/staff_routes.hpp"

#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <string>
#include <vector>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
using staff::Platform;
using staff::StaffRole;

namespace {

constexpr std::string_view kPrefix = "/v1/staff";
constexpr std::size_t kBodyLimit = 64 * 1024;

ServerResponse json(int status, const Json& body) {
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

ServerResponse error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return json(status, body);
}

//クエリの 1 つの値 (最初のもの)。+ は空白、%XX は読み替える (読めなければそのまま)
std::optional<std::string> query_param(const std::string& query, std::string_view name) {
	std::size_t at = 0;
	while (at <= query.size()) {
		const std::size_t end = std::min(query.find('&', at), query.size());
		std::string part = query.substr(at, end - at);
		for (auto& c : part) {
			if (c == '+') c = ' ';
		}
		const std::size_t eq = part.find('=');
		const std::string key = part.substr(0, eq);
		const auto decoded_key = lapilli::url::decode_uri_component(key);
		if ((decoded_key ? *decoded_key : key) == name && !part.empty()) {
			const std::string value = eq == std::string::npos ? std::string() : part.substr(eq + 1);
			const auto decoded = lapilli::url::decode_uri_component(value);
			return decoded ? *decoded : value;
		}
		at = end + 1;
	}
	return std::nullopt;
}

//path の 1 区間 (Hono と同じく読み替え、読めなければそのまま)
std::string path_param(std::string_view raw) {
	const auto decoded = lapilli::url::decode_uri_component(raw);
	return decoded ? *decoded : std::string(raw);
}

Json member_json(const staff::StaffMember& m) {
	Json out = Json::object();
	out["platform"] = std::string(staff::platform_name(m.platform));
	out["platform_user_id"] = m.platform_user_id;
	out["display_name"] = m.display_name;
	out["profile_name"] = m.profile_name;
	out["role"] = std::string(staff::role_name(m.role));
	out["note"] = m.note;
	out["first_seen_at"] = m.first_seen_at;
	out["last_seen_at"] = m.last_seen_at;
	out["updated_at"] = m.updated_at;
	return out;
}

Json role_legend() {
	Json out = Json::array();
	for (const auto role : staff::kStaffRoles) {
		Json item = Json::object();
		item["role"] = std::string(staff::role_name(role));
		item["label"] = std::string(staff::role_label(role));
		Json caps = Json::array();
		for (const auto capability : staff::capabilities_for_role(role)) {
			Json cap = Json::object();
			cap["capability"] = std::string(staff::capability_name(capability));
			cap["label"] = std::string(staff::capability_label(capability));
			caps.push_back(std::move(cap));
		}
		item["capabilities"] = std::move(caps);
		out.push_back(std::move(item));
	}
	return out;
}

Json capability_legend() {
	Json out = Json::array();
	for (const auto capability : staff::kStaffCapabilities) {
		const auto min_role = staff::capability_min_role(capability);
		Json item = Json::object();
		item["capability"] = std::string(staff::capability_name(capability));
		item["label"] = std::string(staff::capability_label(capability));
		item["min_role"] = std::string(staff::role_name(min_role));
		item["min_role_label"] = std::string(staff::role_label(min_role));
		item["owner_only"] = staff::is_owner_only_capability(capability);
		out.push_back(std::move(item));
	}
	return out;
}

// ---- zod (v3) の検査の写し ----

std::string zod_type(const Json& value) {
	if (value.is_null()) return "null";
	if (value.is_boolean()) return "boolean";
	if (value.is_number()) return "number";
	if (value.is_string()) return "string";
	if (value.is_array()) return "array";
	return "object";
}

struct Issues {
	std::vector<std::string> form;
	std::vector<std::pair<std::string, std::vector<std::string>>> fields;

	void field(const std::string& name, std::string message) {
		for (auto& [key, messages] : fields) {
			if (key == name) {
				messages.push_back(std::move(message));
				return;
			}
		}
		fields.push_back({name, {std::move(message)}});
	}
	[[nodiscard]] bool empty() const { return form.empty() && fields.empty(); }

	[[nodiscard]] ServerResponse response() const {
		Json detail = Json::object();
		detail["formErrors"] = form;
		Json field_errors = Json::object();
		for (const auto& [key, messages] : fields) field_errors[key] = messages;
		detail["fieldErrors"] = std::move(field_errors);
		Json body = Json::object();
		body["error"] = "invalid_body";
		body["detail"] = std::move(detail);
		return json(400, body);
	}
};

//UTF-16 の長さ (zod の length は JS の string.length)
std::size_t js_length(std::string_view text) {
	std::size_t units = 0;
	for (std::size_t i = 0; i < text.size();) {
		const auto c = static_cast<unsigned char>(text[i]);
		const std::size_t width = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		units += width == 4 ? 2 : 1;
		i += width;
	}
	return units;
}

std::string js_trim(std::string_view text) {
	//zod の .trim() は String#trim。ASCII の空白と NBSP・全角空白など主なものを落とす
	auto is_space_at = [&text](std::size_t at, bool forward) -> std::size_t {
		static const std::vector<std::string_view> wide = {"\xC2\xA0", "\xE3\x80\x80", "\xEF\xBB\xBF", "\xE2\x80\xA8", "\xE2\x80\xA9"};
		if (forward) {
			const char c = text[at];
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f') return 1;
			for (const auto w : wide) {
				if (text.substr(at, w.size()) == w) return w.size();
			}
		} else {
			const char c = text[at - 1];
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f') return 1;
			for (const auto w : wide) {
				if (at >= w.size() && text.substr(at - w.size(), w.size()) == w) return w.size();
			}
		}
		return 0;
	};
	std::size_t begin = 0;
	std::size_t end = text.size();
	while (begin < end) {
		const auto n = is_space_at(begin, true);
		if (n == 0) break;
		begin += n;
	}
	while (end > begin) {
		const auto n = is_space_at(end, false);
		if (n == 0) break;
		end -= n;
	}
	return std::string(text.substr(begin, end - begin));
}

//z.string()[.trim()].min/max。通れば値を返す
std::optional<std::string> check_string(const Json& body, const std::string& name, bool required, bool trim,
	std::optional<std::size_t> min, std::size_t max, Issues& issues) {
	const auto it = body.find(name);
	if (it == body.end()) {
		if (required) issues.field(name, "Required");
		return std::nullopt;
	}
	if (!it->is_string()) {
		issues.field(name, "Expected string, received " + zod_type(*it));
		return std::nullopt;
	}
	std::string value = it->get<std::string>();
	if (trim) value = js_trim(value);
	bool ok = true;
	if (min && js_length(value) < *min) {
		issues.field(name, "String must contain at least " + std::to_string(*min) + " character(s)");
		ok = false;
	}
	if (js_length(value) > max) {
		issues.field(name, "String must contain at most " + std::to_string(max) + " character(s)");
		ok = false;
	}
	return ok ? std::optional<std::string>(std::move(value)) : std::nullopt;
}

template <class Parse>
auto check_enum(const Json& body, const std::string& name, bool required, std::string_view expected, Parse parse, Issues& issues)
	-> decltype(parse(std::string_view())) {
	const auto it = body.find(name);
	if (it == body.end()) {
		if (required) issues.field(name, "Required");
		return std::nullopt;
	}
	if (!it->is_string()) {
		issues.field(name, "Expected " + std::string(expected) + ", received " + zod_type(*it));
		return std::nullopt;
	}
	const auto text = it->get<std::string>();
	auto parsed = parse(text);
	if (!parsed) issues.field(name, "Invalid enum value. Expected " + std::string(expected) + ", received '" + text + "'");
	return parsed;
}

constexpr std::string_view kPlatformEnum = "'discord' | 'slack'";
constexpr std::string_view kRoleEnum = "'staff' | 'manager' | 'executive'";

//c.req.json().catch(() => null)
Json read_body(const ServerRequest& request) {
	if (request.body.size() > kBodyLimit) return Json(nullptr);
	auto parsed = lapilli::json::try_parse(request.body);
	return parsed ? std::move(*parsed) : Json(nullptr);
}

ServerResponse list(const StaffRouteDeps& deps, const ServerRequest& request) {
	const auto platform_query = query_param(request.query, "platform");
	std::optional<Platform> platform;
	if (platform_query) {
		platform = staff::parse_platform(*platform_query);
		//未知の platform を黙って全件に落とさない
		if (!platform) return error(400, "invalid_platform");
	}
	const auto counts = deps.repo->counts();
	Json members = Json::array();
	for (const auto& member : deps.repo->list(platform)) members.push_back(member_json(member));
	Json counts_json = Json::object();
	std::int64_t executives = 0;
	for (const auto p : staff::kPlatforms) {
		const auto& row = counts.at(p);
		Json item = Json::object();
		item["staff"] = row[0];
		item["manager"] = row[1];
		item["executive"] = row[2];
		counts_json[std::string(staff::platform_name(p))] = std::move(item);
		executives += row[2];
	}
	Json body = Json::object();
	body["members"] = std::move(members);
	body["counts"] = std::move(counts_json);
	//執行役員が 0 人だとキルスイッチを誰も踏めない (Web UI の警告の旗)
	body["has_executive"] = executives > 0;
	body["roles"] = role_legend();
	body["capabilities"] = capability_legend();
	return json(200, body);
}

ServerResponse create(const StaffRouteDeps& deps, const ServerRequest& request) {
	const Json body = read_body(request);
	Issues issues;
	if (!body.is_object()) {
		issues.form.push_back("Expected object, received " + zod_type(body));
		return issues.response();
	}
	const auto platform = check_enum(body, "platform", true, kPlatformEnum, staff::parse_platform, issues);
	const auto user_id = check_string(body, "platform_user_id", true, true, 1, 64, issues);
	const auto display_name = check_string(body, "display_name", false, false, std::nullopt, 200, issues);
	const auto profile_name = check_string(body, "profile_name", false, false, std::nullopt, 200, issues);
	const auto role = check_enum(body, "role", true, kRoleEnum, staff::parse_role, issues);
	const auto note = check_string(body, "note", false, false, std::nullopt, 2000, issues);
	if (!issues.empty()) return issues.response();
	staff::TouchStaffMember input;
	input.platform = *platform;
	input.platform_user_id = *user_id;
	input.display_name = display_name.value_or("");
	input.profile_name = profile_name.value_or("");
	const auto member = deps.repo->upsert_manual(input, *role, note);
	if (!member) return error(400, "invalid_user_id");
	if (deps.access_changed) deps.access_changed(member->platform);
	Json out = Json::object();
	out["member"] = member_json(*member);
	return json(201, out);
}

ServerResponse patch(const StaffRouteDeps& deps, const ServerRequest& request, std::string_view platform_raw, std::string_view user_raw) {
	const auto platform = staff::parse_platform(path_param(platform_raw));
	if (!platform) return error(400, "invalid_platform");
	const Json body = read_body(request);
	Issues issues;
	if (!body.is_object()) {
		issues.form.push_back("Expected object, received " + zod_type(body));
		return issues.response();
	}
	const auto role = check_enum(body, "role", false, kRoleEnum, staff::parse_role, issues);
	const auto note = check_string(body, "note", false, false, std::nullopt, 2000, issues);
	if (!issues.empty()) return issues.response();
	if (!role && !note) {
		issues.form.push_back("role or note is required");
		return issues.response();
	}
	const auto member = deps.repo->update(*platform, path_param(user_raw), {role, note});
	if (!member) return error(404, "not_found");
	if (role && deps.access_changed) deps.access_changed(member->platform);
	Json out = Json::object();
	out["member"] = member_json(*member);
	return json(200, out);
}

ServerResponse remove(const StaffRouteDeps& deps, std::string_view platform_raw, std::string_view user_raw) {
	const auto platform = staff::parse_platform(path_param(platform_raw));
	if (!platform) return error(400, "invalid_platform");
	const bool removed = deps.repo->remove(*platform, path_param(user_raw));
	if (removed && deps.access_changed) deps.access_changed(*platform);
	Json out = Json::object();
	out["ok"] = removed;
	return json(removed ? 200 : 404, out);
}

} // namespace

std::optional<ServerResponse> admin_actor_rejection(web_sso::AdminActor actor) {
	Json body = Json::object();
	switch (actor) {
	case web_sso::AdminActor::Allowed:
		return std::nullopt;
	case web_sso::AdminActor::NotConfigured:
		body["error"] = "admin_token_not_configured";
		body["reason"] = "管理トークンが Cc に設定されていないため、 更新は受け付けません。 Cc の env CONCORDIA_ADMIN_TOKEN を設定してください。";
		return json(403, body);
	case web_sso::AdminActor::Missing:
		body["error"] = "admin_token_required";
		body["reason"] = "ヘッダー " + std::string(web_sso::kAdminTokenHeader) + " に管理トークンを付けてください。";
		return json(401, body);
	case web_sso::AdminActor::Mismatch:
		body["error"] = "admin_token_mismatch";
		body["reason"] = "管理トークンが一致しません。";
		return json(403, body);
	}
	return std::nullopt;
}

std::optional<ServerResponse> handle_staff(const StaffRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	if (path != kPrefix && path.rfind(std::string(kPrefix) + "/", 0) != 0) return std::nullopt;
	if (!deps.repo) return error(503, "staff_unavailable");
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (path == kPrefix) {
		if (read) return list(deps, request);
		if (request.method == "POST") {
			if (auto rejected = admin_actor_rejection(context.admin_actor)) return rejected;
			return create(deps, request);
		}
		return error(404, "not_found");
	}
	//"/v1/staff/:platform/:userId" (区間はちょうど 2 つ、どちらも空でない)
	const std::string_view rest = path.substr(kPrefix.size() + 1);
	const auto slash = rest.find('/');
	if (slash == std::string_view::npos) return error(404, "not_found");
	const auto platform_raw = rest.substr(0, slash);
	const auto user_raw = rest.substr(slash + 1);
	if (platform_raw.empty() || user_raw.empty() || user_raw.find('/') != std::string_view::npos) return error(404, "not_found");
	if (request.method != "PATCH" && request.method != "DELETE") return error(404, "not_found");
	//行為者の確認は platform の検査より先 (TS 版の middleware の順)
	if (auto rejected = admin_actor_rejection(context.admin_actor)) return rejected;
	if (request.method == "PATCH") return patch(deps, request, platform_raw, user_raw);
	return remove(deps, platform_raw, user_raw);
}

} // namespace concordia::http
