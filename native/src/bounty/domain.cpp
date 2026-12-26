// Domain: bug-bounty
#include "bounty/domain.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <charconv>
#include <map>

namespace concordia::bounty {

using lapilli::text::ascii_lower;
using lapilli::text::js_trim;

namespace {

constexpr std::size_t kMaxNameChars = 32;
constexpr const char* kAnonymous = "匿名";

bool contains(const std::vector<std::string>& values, std::string_view value) { return std::find(values.begin(), values.end(), value) != values.end(); }

const std::map<std::string, std::vector<std::string>, std::less<>>& transitions() {
	static const std::map<std::string, std::vector<std::string>, std::less<>> kTransitions = {
		{"received", {"needs_info", "rejected", "duplicate", "accepted", "withdrawn"}},
		{"needs_info", {"received", "rejected", "duplicate", "accepted", "withdrawn"}},
		{"rejected", {"accepted"}},
		{"duplicate", {"accepted", "rejected"}},
		{"accepted", {"fix_pending", "rejected", "duplicate"}},
		{"fix_pending", {"fixing", "fix_submitted", "deployed", "rejected", "duplicate"}},
		{"fixing", {"fix_pending", "fix_submitted", "deployed", "rejected", "duplicate"}},
		{"fix_submitted", {"fix_pending", "deployed", "rejected", "duplicate"}},
		{"deployed", {}},
		{"withdrawn", {}},
	};
	return kTransitions;
}

std::size_t code_points(std::string_view text) {
	return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

const Project* match_code(const std::string& code, const std::vector<Project>& registered) {
	const Project* folded = nullptr;
	int hits = 0;
	for (const auto& project : registered) {
		if (project.code == code) return &project;
		if (ascii_lower(project.code) != ascii_lower(code)) continue;
		folded = &project;
		++hits;
	}
	return hits == 1 ? folded : nullptr;
}

bool in_company(const Project& project, const std::vector<std::string>& company) {
	return std::any_of(company.begin(), company.end(), [&](const std::string& candidate) {
		const auto name = ascii_lower(js_trim(candidate));
		return name == ascii_lower(project.code) || name == ascii_lower(js_trim(project.project));
	});
}

} // namespace

const std::vector<std::string>& statuses() {
	static const std::vector<std::string> kStatuses = {"received", "needs_info", "rejected", "duplicate", "accepted", "fix_pending", "fixing", "fix_submitted", "deployed", "withdrawn"};
	return kStatuses;
}

bool is_status(std::string_view status) { return contains(statuses(), status); }

bool can_move(std::string_view from, std::string_view to) {
	const auto it = transitions().find(from);
	return it != transitions().end() && contains(it->second, to);
}

Intake normalize_intake(const std::optional<std::string>& project, const std::string& what_happened, const std::string& repro_steps) {
	auto code = js_trim(project.value_or(""));
	return {code.empty() ? std::nullopt : std::optional(std::move(code)), js_trim(what_happened), js_trim(repro_steps)};
}

bool misses_what_happened(const std::string& what_happened) { return js_trim(what_happened).empty(); }

std::optional<std::string> intake_key(const std::string& platform, const std::string& client_key, const std::string& session_id, const Intake& intake) {
	const auto key = js_trim(client_key);
	if (platform != "session") return key.empty() ? std::nullopt : std::optional(platform + ":" + key);
	const auto prefix = "session:" + js_trim(session_id);
	if (!key.empty()) return prefix + ":key:" + key;
	const auto body = lapilli::json::stringify(Json::array({org::or_null(intake.project), intake.what_happened, intake.repro_steps}));
	return prefix + ":body:" + lapilli::crypto::sha256_hex(body);
}

std::optional<Project> resolve_project(const std::optional<std::string>& code, const std::vector<Project>& registered, const CompanyProjects& company) {
	const auto wanted = js_trim(code.value_or(""));
	if (wanted.empty()) return std::nullopt;
	const auto* project = match_code(wanted, registered);
	if (!project) throw BountyError("unknown_project");
	if (company && !in_company(*project, *company)) throw BountyError("project_outside_company_scope");
	return *project;
}

std::optional<std::string> normalize_public_name(const std::optional<std::string>& raw) {
	auto name = js_trim(raw.value_or(""));
	if (name.empty()) return std::nullopt;
	const auto lower = ascii_lower(name);
	const bool forbidden = name.find_first_of("@<>`\\\r\n\t") != std::string::npos || lower.find("http://") != std::string::npos || lower.find("https://") != std::string::npos;
	if (forbidden || code_points(name) > kMaxNameChars) throw BountyError("public_name_invalid");
	return name;
}

std::string display_name(std::string_view kind, const std::optional<std::string>& public_name) {
	auto name = js_trim(public_name.value_or(""));
	if (name.empty()) name = kAnonymous;
	return kind == "session" ? "AI セッション (依頼者: " + name + ")" : name;
}

bool may_publish(bool project_public, const Json& report) {
	static const std::vector<std::string> kAccepted = {"accepted", "fix_pending", "fixing", "fix_submitted", "deployed"};
	const auto status = report.at("status").get<std::string>();
	if (!project_public || report.at("verdict") != "accepted" || !contains(kAccepted, status)) return false;
	return report.at("sensitive") != 1 || status == "deployed";
}

Json public_report(const Json& report, const std::string& reporter) {
	const auto title = org::text_of(report, "public_title");
	return Json{{"report_id", report.at("id")}, {"project", report.at("project_code")}, {"title", title.value_or("(題名未設定)")}, {"summary", report.at("public_summary")},
		{"severity", report.at("severity")}, {"status", report.at("status")}, {"reporter", reporter}, {"received_at", report.at("received_at")},
		{"deployed_at", report.at("deployed_at")}, {"actio_source_ref", report.at("id")}};
}

bool may_hotfix(const Json& report, const HotfixLimits& limits) {
	return report.at("verdict") == "accepted" && report.at("hotfix_eligible") == 1 && limits.revisor_workflow == "revisor" && org::text_of(report, "actio_task_ref").value_or("") != "" &&
		report.at("status") == "fix_pending" && report.at("hotfix_started_at").is_null() && limits.started_today < limits.daily_limit;
}

std::int64_t hotfix_daily_limit(const std::optional<std::string>& raw) {
	constexpr std::int64_t kDefault = 5;
	const auto text = js_trim(raw.value_or(""));
	std::int64_t value = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	return error == std::errc() && end == text.data() + text.size() && value >= 0 ? value : kDefault;
}

std::string fix_branch(const std::string& report_id) {
	std::string name;
	for (const char c : report_id.starts_with("br_") ? report_id.substr(3) : report_id) {
		if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) name += c;
	}
	name = ascii_lower(name.substr(0, 10));
	return "fix/bounty-" + (name.empty() ? std::string("report") : name);
}

bool same_key(const std::optional<std::string>& expected, const std::optional<std::string>& provided) {
	const auto want = js_trim(expected.value_or(""));
	const auto got = js_trim(provided.value_or(""));
	return !want.empty() && !got.empty() && lapilli::crypto::constant_time_equal(lapilli::crypto::sha256_hex(want), lapilli::crypto::sha256_hex(got));
}

} // namespace concordia::bounty
