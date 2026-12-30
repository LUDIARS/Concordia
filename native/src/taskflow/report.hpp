// Domain: taskflow
// 棚卸しの日次の記録と、その要約の文 (TS 版 src/taskflow/triage-report.ts の写し)。
// 記録は TS 版と同じ JSON の形で actio_triage_days.report に置く (TS 版が書いた記録もそのまま読める)。
#pragma once
#include "taskflow/policy.hpp"

#include <lapilli/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace concordia::taskflow {

struct ReportEntry {
	std::string id;
	std::string title;
	TriageCategory category = TriageCategory::work;
	std::string reason;
};

struct ProjectReport {
	std::string project;
	std::optional<std::string> error;	//"timeout" | "unavailable"
	std::vector<ReportEntry> entries;
};

struct TriageReport {
	std::string date;
	std::vector<ProjectReport> projects;
	bool discovery_failed = false;
	std::size_t proposal_count = 0;
};

//TS 版の JSON.stringify(report) と同じ鍵の順
lapilli::Json report_json(const TriageReport& report);
//保存された記録を読む。形が違えば std::invalid_argument
TriageReport parse_report(const lapilli::Json& value);

//TS 版 summarizeTriage (include_review_details が false なら「人の確認待ち」の各行を出さない)
std::string summarize_triage(const TriageReport& report, bool include_review_details = true);

//title.replace(/[\r\n]+/g, " ")
std::string one_line(std::string_view text);

} // namespace concordia::taskflow
