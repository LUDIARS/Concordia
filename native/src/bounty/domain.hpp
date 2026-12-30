// Domain: bug-bounty
// バグバウンティの決まり (TS 版 src/bounty/{report-state,intake,project-scope,reporter,public-view,fix-policy,operator-auth}.ts。計画の決定 64、P9)。
// どれも入出力の無い関数。報告の行は表の列の JSON のまま持つ。
// Thread-safety: thread-safe
#pragma once
#include "org/store.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::bounty {

using lapilli::json::Json;

inline constexpr std::size_t kMaxTextChars = 4000;
inline constexpr std::size_t kMaxReasonChars = 1000;	//再審の理由・閉じる根拠

//口が断る理由。code は TS 版の error の値
class BountyError : public std::runtime_error {
public:
	explicit BountyError(std::string code, std::vector<std::string> details = {}) : std::runtime_error(code), code(std::move(code)), details(std::move(details)) {}
	std::string code;
	std::vector<std::string> details;	//仕分けの結果のどの欄が違うか
};

//---- 状態

const std::vector<std::string>& statuses();
bool is_status(std::string_view status);
bool can_move(std::string_view from, std::string_view to);

//---- 受付

struct Intake {
	std::optional<std::string> project;
	std::string what_happened;
	std::string repro_steps;
};
Intake normalize_intake(const std::optional<std::string>& project, const std::string& what_happened, const std::string& repro_steps);
bool misses_what_happened(const std::string& what_happened);
//冪等キー。人の経路 (discord・cocoiru) で client_key が無ければ nullopt
std::optional<std::string> intake_key(const std::string& platform, const std::string& client_key, const std::string& session_id, const Intake& intake);

//---- 対象プロジェクト

struct Project {
	std::string code;
	std::string project;
};
using CompanyProjects = std::optional<std::vector<std::string>>;	//nullopt は本社 (制限なし)

//空なら nullopt。unknown_project・project_outside_company_scope を投げる
std::optional<Project> resolve_project(const std::optional<std::string>& code, const std::vector<Project>& registered, const CompanyProjects& company);

//---- 報告者

struct PersonKey {
	std::optional<std::string> company_id;	//無ければ本社
	std::string platform;
	std::string user_id;
};
//空なら nullopt (匿名へ戻す)。使えない名前は public_name_invalid
std::optional<std::string> normalize_public_name(const std::optional<std::string>& raw);
//kind は person / session
std::string display_name(std::string_view kind, const std::optional<std::string>& public_name);

//---- 公開

bool may_publish(bool project_public, const Json& report);
Json public_report(const Json& report, const std::string& reporter);

//---- hotfix

struct HotfixLimits {
	std::optional<std::string> revisor_workflow;
	std::int64_t started_today = 0;
	std::int64_t daily_limit = 0;
};
bool may_hotfix(const Json& report, const HotfixLimits& limits);
//空・読めない値は既定 (5)。0 で hotfix を止める
std::int64_t hotfix_daily_limit(const std::optional<std::string>& raw);
std::string fix_branch(const std::string& report_id);

//人の代わりに報告する経路の鍵。ハッシュ同士を比べる
bool same_key(const std::optional<std::string>& expected, const std::optional<std::string>& provided);

} // namespace concordia::bounty
