// Domain: taskflow
// 棚卸しの記録と要約 (TS 版 triage-report.ts の写し)。説明は report.hpp。
#include "taskflow/report.hpp"

#include <lapilli/text.hpp>

#include <stdexcept>

namespace concordia::taskflow {

using lapilli::Json;

std::string one_line(std::string_view text) {
	std::string out;
	bool in_break = false;
	for (const char c : text) {
		if (c == '\r' || c == '\n') {
			if (!in_break) out.push_back(' ');
			in_break = true;
			continue;
		}
		in_break = false;
		out.push_back(c);
	}
	return out;
}

Json report_json(const TriageReport& report) {
	Json projects = Json::array();
	for (const auto& project : report.projects) {
		Json entries = Json::array();
		for (const auto& entry : project.entries) {
			Json row = Json::object();
			row["id"] = entry.id;
			row["title"] = entry.title;
			row["category"] = category_name(entry.category);
			row["reason"] = entry.reason;
			entries.push_back(std::move(row));
		}
		Json item = Json::object();
		item["project"] = project.project;
		item["entries"] = std::move(entries);
		if (project.error) item["error"] = *project.error;
		projects.push_back(std::move(item));
	}
	Json out = Json::object();
	out["date"] = report.date;
	out["projects"] = std::move(projects);
	out["discoveryFailed"] = report.discovery_failed;
	out["proposalCount"] = report.proposal_count;
	return out;
}

TriageReport parse_report(const Json& value) {
	const auto text = [](const Json& object, const char* key) {
		const auto found = object.find(key);
		if (found == object.end() || !found->is_string()) throw std::invalid_argument(std::string("triage report: ") + key);
		return found->get<std::string>();
	};
	if (!value.is_object()) throw std::invalid_argument("triage report: not an object");
	TriageReport report;
	report.date = text(value, "date");
	const auto failed = value.find("discoveryFailed");
	report.discovery_failed = failed != value.end() && failed->is_boolean() && failed->get<bool>();
	const auto count = value.find("proposalCount");
	if (count != value.end() && count->is_number_unsigned()) report.proposal_count = count->get<std::size_t>();
	const auto projects = value.find("projects");
	if (projects == value.end() || !projects->is_array()) throw std::invalid_argument("triage report: projects");
	for (const auto& item : *projects) {
		if (!item.is_object()) throw std::invalid_argument("triage report: project");
		ProjectReport project;
		project.project = text(item, "project");
		if (const auto error = item.find("error"); error != item.end() && error->is_string()) project.error = error->get<std::string>();
		const auto entries = item.find("entries");
		if (entries == item.end() || !entries->is_array()) throw std::invalid_argument("triage report: entries");
		for (const auto& row : *entries) {
			if (!row.is_object()) throw std::invalid_argument("triage report: entry");
			const auto category = parse_category(text(row, "category"));
			if (!category) throw std::invalid_argument("triage report: category");
			project.entries.push_back({text(row, "id"), text(row, "title"), *category, text(row, "reason")});
		}
		report.projects.push_back(std::move(project));
	}
	return report;
}

namespace {

std::string counts(const std::vector<const ReportEntry*>& rows) {
	std::vector<std::string> parts;
	for (const auto category : kTriageCategories) {
		std::size_t n = 0;
		for (const auto* row : rows) n += row->category == category ? 1 : 0;
		parts.push_back(std::string(category_label(category)) + " " + std::to_string(n) + " 件");
	}
	return lapilli::text::js_join(parts, " / ");
}

} // namespace

std::string summarize_triage(const TriageReport& report, bool include_review_details) {
	std::vector<const ReportEntry*> entries;
	std::size_t unavailable = 0;
	for (const auto& project : report.projects) {
		for (const auto& entry : project.entries) entries.push_back(&entry);
		if (project.error && !project.error->empty()) ++unavailable;
	}
	const std::string coverage = report.discovery_failed
		? "プロジェクト一覧を取得できず、対象件数は不明。"
		: "取得失敗・時間切れ " + std::to_string(unavailable) + " / " + std::to_string(report.projects.size()) + " プロジェクト。";
	std::vector<std::string> lines{
		"Actio 朝の棚卸し " + report.date + " (JST)",
		"取得済み未着手 " + std::to_string(entries.size()) + " 件。整理案 " + std::to_string(report.proposal_count) + " 件。 " + coverage,
		counts(entries),
	};
	for (const auto& project : report.projects) {
		std::vector<const ReportEntry*> rows;
		for (const auto& entry : project.entries) rows.push_back(&entry);
		const std::string state = project.error && !project.error->empty()
			? (*project.error == "timeout" ? "時間切れ" : "取得失敗")
			: counts(rows);
		lines.push_back("\n[" + project.project + "] " + state);
		for (const auto& entry : project.entries) {
			if (!include_review_details && entry.category == TriageCategory::review) continue;
			lines.push_back("- [" + std::string(category_label(entry.category)) + "] actio:" + entry.id + " " + one_line(entry.title) + " — "
				+ entry.reason);
		}
	}
	return lapilli::text::js_join(lines, "\n");
}

} // namespace concordia::taskflow
