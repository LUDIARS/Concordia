// Domain: chat-platforms
// 審査レポートの文書の本文 (P7j)。説明は review_report_render.hpp。
#include "notify/review_report_render.hpp"

#include "desk/policy.hpp"
#include "notify/review_report_text.hpp"

#include <algorithm>
#include <concepts>
#include <map>

namespace concordia::notify {

namespace {

using lapilli::Json;

void append(std::vector<std::string>& to, std::vector<std::string> from) {
	for (auto& item : from) to.push_back(std::move(item));
}

std::string location_of(const Json* fields) {
	auto file = text_of(field(fields, "file"));
	if (!file) file = text_of(field(fields, "path"));
	if (!file) return "";
	const auto line = number_of(field(fields, "line"));
	return "  " + *file + (line ? ":" + js_number(*line) : "");
}

std::string reviewer_label(const Json* value) {
	const auto reviewer = text_of(value);
	if (!reviewer) return "未実施";
	return *reviewer == "skipped" ? "スキップ (モデルレビューを実施していません)" : *reviewer;
}

std::optional<std::string> violation_line(const Json* value) {
	const auto* fields = as_fields(value);
	if (!fields) return text_of(value);
	auto message = text_of(field(fields, "message"));
	if (!message) message = text_of(field(fields, "rule"));
	if (!message) return std::nullopt;
	const auto severity = text_of(field(fields, "severity"));
	return (severity ? "[" + *severity + "] " : std::string()) + *message + location_of(fields);
}

std::optional<std::string> function_line(const Json* value) {
	const auto* fields = as_fields(value);
	if (!fields) return text_of(value);
	auto name = text_of(field(fields, "name"));
	if (!name) name = text_of(field(fields, "qualifiedName"));
	if (!name) name = text_of(field(fields, "id"));
	if (!name) return std::nullopt;
	return *name + location_of(fields);
}

std::optional<std::string> gate_line(const Json* value) {
	const auto* fields = as_fields(value);
	if (!fields) return text_of(value);
	auto name = text_of(field(fields, "name"));
	if (!name) name = text_of(field(fields, "id"));
	if (!name) name = text_of(field(fields, "gate"));
	const auto* pass = field(fields, "pass");
	std::optional<std::string> verdict;
	if (pass && pass->is_boolean()) verdict = pass->get<bool>() ? "通過" : "不合格";
	else verdict = text_of(field(fields, "status"));
	auto message = text_of(field(fields, "message"));
	if (!message) message = text_of(field(fields, "detail"));
	if (!name && !message) return std::nullopt;
	std::vector<std::string> parts{name.value_or("ゲート")};
	if (verdict) parts.push_back(*verdict);
	if (message) parts.push_back(*message);
	return join_lines(parts, " — ");
}

template <std::invocable<const lapilli::Json*> F>
std::vector<std::string> collect(const Json* list, F line_of) {
	std::vector<std::string> out;
	for (const auto* item : list_of(list)) {
		if (auto line = line_of(item)) out.push_back(std::move(*line));
	}
	return out;
}

std::string security_line(const Json* value) {
	const auto* fields = as_fields(value);
	if (!fields) return "セキュリティスキャン: 未実施";
	const auto status = text_of(field(fields, "status")).value_or("結果不明");
	const auto reason = text_of(field(fields, "reason"));
	if (status == "skipped") return "セキュリティスキャン: スキップ — " + reason.value_or("理由は記録されていません");
	const auto threshold = text_of(field(fields, "failOnSeverity"));
	const auto total = number_of(field(fields, "totalFindings"));
	return "セキュリティスキャン: " + security_status_label(status) + " / 検出 " + (total ? js_number(*total) : std::string("未取得")) + " 件" +
		(threshold ? " (閾値 " + *threshold + ")" : "") + (reason ? " — " + *reason : "");
}

std::vector<std::string> security_findings(const Json* value) {
	std::vector<std::string> out;
	for (const auto* item : list_of(field(as_fields(value), "findings"))) {
		const auto* finding = as_fields(item);
		const auto rule = text_of(field(finding, "rule"));
		if (!finding || !rule) continue;
		out.push_back("[" + text_of(field(finding, "severity")).value_or("重大度不明") + "] " + *rule + location_of(finding));
	}
	return out;
}

std::string joined_strings(const Json* value) {
	auto joined = join_lines(strings_of(value), ", ");
	return joined.empty() ? "—" : joined;
}

std::vector<std::string> plan_lines(const Json* value) {
	const auto* plan = as_fields(value);
	if (!plan) return {"レビュー計画は記録されていません。"};
	const auto* source = field(plan, "source");
	const bool advised = source && source->is_string() && source->get<std::string>() == "advised";
	std::vector<std::string> lines{"計画元: " +
		(advised ? "管制プランナー (" + text_of(field(plan, "advisor")).value_or("名称未記録") + ")" : std::string("決定的ルール"))};
	if (const auto advisor_error = text_of(field(plan, "advisorError"))) lines.push_back("管制プランナー: " + *advisor_error + " — 決定的な計画を使用");
	if (const auto* profile = as_fields(field(plan, "changeProfile"))) {
		const auto files = number_of(field(profile, "changedFiles"));
		const auto changed = number_of(field(profile, "changedLines"));
		lines.push_back("変更種別: " + joined_strings(field(profile, "kinds")));
		lines.push_back("変更規模: " + (files ? js_number(*files) : std::string("未取得")) + " ファイル / " + (changed ? js_number(*changed) : std::string("未取得")) + " 行");
		lines.push_back("動作面: " + joined_strings(field(profile, "runtimeSurfaces")));
	}
	if (const auto* review = as_fields(field(plan, "review"))) {
		auto label = text_of(field(review, "label"));
		if (!label) label = text_of(field(review, "tier"));
		lines.push_back("レビュー方式: " + label.value_or("—"));
	}
	std::vector<std::string> stages;
	for (const auto* item : list_of(field(plan, "stages"))) {
		const auto* stage = as_fields(item);
		const auto id = text_of(field(stage, "id"));
		if (!stage || !id) continue;
		const auto* run = field(stage, "run");
		const bool skipped = run && run->is_boolean() && !run->get<bool>();
		stages.push_back(std::string("- ") + (skipped ? "—" : "○") + " " + *id + " : " + (skipped ? "スキップ — " : "") +
			text_of(field(stage, "reason")).value_or("理由未記録"));
	}
	if (!stages.empty()) {
		lines.push_back("ステージ:");
		append(lines, std::move(stages));
	}
	std::vector<std::string> skipped_tests;
	for (const auto* item : list_of(field(as_fields(field(plan, "testSelection")), "skipped"))) {
		const auto* test = as_fields(item);
		const auto name = text_of(field(test, "name"));
		if (name) skipped_tests.push_back(*name + " — " + text_of(field(test, "reason")).value_or("理由未記録"));
	}
	lines.push_back("省略した登録テスト:");
	append(lines, bullet_lines(skipped_tests, "省略した登録テストはありません。"));
	return lines;
}

std::string review_text_block(const Json* fields, const std::string& title = "レビュー本文") {
	if (!has_field(fields, "reviewerOutput")) {
		return section(title, {"この記録は Revisor がレビュー本文を保存する前の形式のため、本文は未取得です。"});
	}
	return section(title, {text_of(field(fields, "reviewerOutput")).value_or("レビュー本文は記録されていません。")});
}

std::string conclusion_text(const Json* value) {
	const auto conclusion = text_of(value);
	if (conclusion == "success") return "審査を通過しました。";
	if (conclusion == "action_required") return "人間の対応が必要です。";
	return "結論を判別できません (" + conclusion.value_or("未記録") + ")。";
}

std::string factor_line(const pr::RiskFactor& factor) { return (factor.points > 0 ? "+" : "") + js_number(factor.points) + " " + factor.detail; }

//---- 記録 1 件 (test-forum-report-entry.ts) ----

struct EntryBody {
	std::string title;
	std::vector<std::string> blocks;
};

constexpr const char* kStartedText = "審査を開始しました。各段階の開始と結果をこのスレッドへ記録します。";

std::vector<std::string> stage_blocks(const std::string& stage, const Json* value) {
	if (stage == "tests") return tests_stage_blocks(value);
	if (stage == "anatomia") return anatomia_stage_blocks(value);
	if (stage == "security") return security_stage_blocks(value);
	if (stage == "review") return review_stage_blocks(value);
	return {std::string(kUnsupportedContentNotice)};
}

std::vector<std::string> text_blocks(const EntryContent& content) {
	switch (content.kind) {
	case EntryContentKind::text:
		return {content.text};
	case EntryContentKind::masked:
		return {masked_content_notice(content.rules)};
	case EntryContentKind::unreadable:
		return {std::string(kUnreadableContentNotice)};
	case EntryContentKind::structured:
		break;
	}
	return {std::string(kUnsupportedContentNotice)};
}

EntryBody start_entry(const EntryContent& content) {
	if (content.kind == EntryContentKind::text) {
		const auto key = desk::js_trim_all(content.text);
		if (key == "Review queued.") return {"審査待ち", {"審査の順番待ちに登録しました。開始すると、各段階の開始と結果をこのスレッドへ記録します。"}};
		if (key == "Review worker started." || key == "Review started.") return {"レビュー開始", {kStartedText}};
	}
	EntryBody body{"レビュー開始", {"審査を開始しました。"}};
	append(body.blocks, text_blocks(content));
	return body;
}

EntryBody stage_entry(const std::string& stage, const pr::ReviewReportEntry& entry, const EntryContent& content) {
	const auto title = review_stage_label(stage) + " — " + report_entry_status_label(entry.status);
	if (content.kind == EntryContentKind::structured) return {title, stage_blocks(stage, &content.value)};
	if (content.kind != EntryContentKind::text) return {title, text_blocks(content)};
	static const std::map<std::string, std::string> notes = {
		{"Check started.", "この段階を開始しました。結果はこのスレッドへ記録します。"},
		{"Reused from an equivalent completed review stage.", "同じ内容で完了済みの審査段階の結果を引き継いだため、この段階は実行していません。"},
	};
	const auto found = notes.find(desk::js_trim_all(content.text));
	const auto note = found == notes.end() ? content.text : found->second;
	return {title, {entry.status == "skipped" ? "スキップ理由: " + note : note}};
}

std::optional<std::string> review_text_posted_as(const Json* final_value, const pr::ReviewReport& report) {
	const auto final_text = text_of(field(as_fields(final_value), "reviewerOutput"));
	if (!final_text) return std::nullopt;
	const auto stage = std::find_if(report.entries.begin(), report.entries.end(),
		[](const pr::ReviewReportEntry& item) { return item.id == "stage:review" && item.status == "passed"; });
	if (stage == report.entries.end()) return std::nullopt;
	const auto content = read_entry_content(stage->content);
	if (content.kind != EntryContentKind::structured || text_of(field(as_fields(&content.value), "reviewerOutput")) != final_text) return std::nullopt;
	return review_stage_label("review") + " — " + report_entry_status_label(stage->status);
}

EntryBody final_entry(const pr::ReviewReportEntry& entry, const EntryContent& content, const pr::ReviewReport& report) {
	if (entry.status == "failed") return {"審査失敗", {"審査の実行に失敗しました。", section("エラー", text_blocks(content))}};
	const std::string verdict = entry.status == "passed" ? "通過"
		: entry.status == "action_required"			 ? "人間の対応が必要"
													 : report_entry_status_label(entry.status);
	const auto title = "レビュー完了 — " + verdict;
	if (content.kind != EntryContentKind::structured) return {title, text_blocks(content)};
	return {title, final_outcome_blocks(&content.value, review_text_posted_as(&content.value, report))};
}

} // namespace

std::vector<std::string> tests_stage_blocks(const Json* value) {
	const auto checks = report_checks_of(value);
	if (!checks) return {"登録テストの結果を読み取れませんでした。"};
	return {section("登録テスト: " + check_summary(*checks), check_sections(*checks))};
}

std::vector<std::string> anatomia_stage_blocks(const Json* value) {
	const auto* fields = as_fields(value);
	if (!fields) return {"Anatomia 解析の結果を読み取れませんでした。"};
	std::vector<std::string> domains;
	for (const auto* domain : list_of(field(fields, "domains"))) {
		auto name = text_of(domain);
		if (!name) name = text_of(field(as_fields(domain), "name"));
		if (name) domains.push_back(*name);
	}
	const auto* verify = as_fields(field(fields, "verify"));
	const auto* pass = field(verify, "pass");
	const std::string verdict = pass && pass->is_boolean() ? (pass->get<bool>() ? "通過" : "不合格") : "未取得";
	const auto gates = collect(field(verify, "gates"), gate_line);
	const auto violations = collect(field(fields, "changedViolations"), violation_line);
	const auto functions = collect(field(fields, "changedFunctions"), function_line);
	std::vector<std::string> head{"対象ドメイン: " + (domains.empty() ? std::string("なし") : join_lines(domains, ", ")), "アーキテクチャ検証: " + verdict};
	for (const auto& gate : gates) head.push_back("- " + gate);
	return {join_lines(head, "\n"), section("アーキテクチャ違反", bullet_lines(violations, "アーキテクチャ違反はありません。")),
		section("変更した関数 (" + std::to_string(functions.size()) + " 件)", bullet_lines(functions, "変更した関数の記録はありません。"))};
}

std::vector<std::string> security_stage_blocks(const Json* value) {
	const auto* fields = as_fields(value);
	if (!fields || text_of(field(fields, "status")) == "skipped") return {security_line(value)};
	return {security_line(value), section("セキュリティ finding", bullet_lines(security_findings(value), "セキュリティ finding はありません。"))};
}

std::vector<std::string> review_stage_blocks(const Json* value) {
	const auto* fields = as_fields(value);
	if (!fields) return {"モデルレビューの結果を読み取れませんでした。"};
	return {"レビュアー: " + reviewer_label(field(fields, "reviewer")), section("レビュー計画", plan_lines(field(fields, "plan"))), review_text_block(fields)};
}

std::vector<std::string> final_outcome_blocks(const Json* value, const std::optional<std::string>& review_text_posted_as) {
	const auto* fields = as_fields(value);
	if (!fields) return {"最終結果の内容を読み取れませんでした。"};
	const auto* gate = as_fields(field(fields, "anatomiaGate"));
	const auto checks = report_checks_of(field(fields, "ci"));
	const auto reused = strings_of(field(fields, "reusedStages"));
	const bool review_reused = std::find(reused.begin(), reused.end(), "review") != reused.end();
	std::vector<std::string> summary{"結論: " + conclusion_text(field(fields, "conclusion")), "レビュアー: " + reviewer_label(field(fields, "reviewer"))};
	if (gate) {
		summary.push_back("Anatomia 前段ゲート: " + text_of(field(gate, "status")).value_or("結果不明") + " — " + text_of(field(gate, "message")).value_or("説明なし"));
	}
	summary.push_back(security_line(field(fields, "security")));
	if (has_field(fields, "reusedStages")) {
		std::vector<std::string> labels;
		for (const auto& stage : reused) labels.push_back(review_stage_label(stage));
		const auto joined = join_lines(labels, ", ");
		summary.push_back("引き継いだ審査段階: " + (joined.empty() ? std::string("なし") : joined));
	}
	const std::string review_title = review_reused ? "レビュー本文 (前回の審査から引き継ぎ)" : "レビュー本文";
	return {
		join_lines(summary, "\n"),
		section("ブロック理由", bullet_lines(strings_of(field(fields, "reasons")), "ブロック理由はありません。")),
		section("所見 (マージは止めない)", bullet_lines(strings_of(field(fields, "advisories")), "所見はありません。")),
		checks ? section("登録チェック: " + check_summary(*checks), check_sections(*checks)) : section("登録チェック", {"登録チェックの結果は記録されていません。"}),
		review_text_posted_as ? section(review_title, {"「" + *review_text_posted_as + "」の投稿に全文を掲載しています。"}) : review_text_block(fields, review_title),
	};
}

RenderedReportEntry render_report_entry(const pr::ReviewReportEntry& entry, const pr::ReviewReport& report) {
	const auto content = read_entry_content(entry.content);
	EntryBody body;
	if (entry.id == "review-start") {
		body = start_entry(content);
	} else if (entry.id == "final") {
		body = final_entry(entry, content, report);
	} else if (entry.id.starts_with("stage:")) {
		body = stage_entry(entry.id.substr(6), entry, content);
	} else {
		const auto label = desk::js_trim_all(entry.label);
		body.title = (label.empty() ? std::string("審査記録") : label) + " — " + report_entry_status_label(entry.status);
		body.blocks = content.kind == EntryContentKind::text || content.kind == EntryContentKind::masked ? text_blocks(content)
																										 : std::vector<std::string>{std::string(kUnsupportedContentNotice)};
	}
	std::vector<std::string> parts{"日時: " + format_report_time(entry.at)};
	append(parts, std::move(body.blocks));
	return {body.title, join_lines(parts, "\n\n")};
}

namespace {

std::string risk_block(const pr::LocalPrDetail& detail) {
	std::string score = "未算定";
	if (detail.risk_score) {
		score = js_number(*detail.risk_score) + " / 100" + (detail.risk_band_label && !detail.risk_band_label->empty() ? " (" + *detail.risk_band_label + ")" : "") +
			(detail.risk_threshold ? " · 閾値 " + js_number(*detail.risk_threshold) : "");
	}
	std::vector<std::string> breakdown;
	if (detail.merge_risk_factors) {
		std::vector<std::string> lines;
		for (const auto& factor : *detail.merge_risk_factors) lines.push_back(factor_line(factor));
		breakdown = bullet_lines(lines, "加点要因はありません。");
	} else if (!detail.risk_score) {
		breakdown = {"マージリスクは算定されていません。"};
	} else {
		breakdown = {"内訳は Revisor から取得できませんでした。"};
	}
	std::vector<std::string> lines{score, "内訳:"};
	append(lines, std::move(breakdown));
	return section("マージリスク", lines);
}

std::string runtime_block(const pr::LocalPrDetail& detail) {
	if (!detail.runtime_verification) return section("動作確認の必要性", {"動作確認の判定はまだありません。"});
	const auto& runtime = *detail.runtime_verification;
	const auto evidence = join_lines(runtime.evidence, ", ");
	std::vector<std::string> factors;
	for (const auto& factor : runtime.factors) factors.push_back(factor_line(factor));
	std::vector<std::string> lines{std::string("判定: ") + (runtime.required ? "人間による動作確認が必要" : "登録テストで足りる"),
		"スコア: " + (runtime.score ? js_number(*runtime.score) : std::string("未算定")) + " / 100", "動作テストの通過: " + (evidence.empty() ? std::string("—") : evidence),
		"内訳:"};
	append(lines, bullet_lines(factors, "加点要因はありません。"));
	return section("動作確認の必要性", lines);
}

std::string checks_block(const pr::LocalPrDetail& detail) {
	std::vector<ReportCheck> checks;
	for (const auto& check : detail.checks) checks.push_back(report_check_from_result(check));
	if (!detail.tests_ran && checks.empty()) return section("登録チェック", {"登録チェックの結果は未取得です。"});
	return section("登録チェック: " + check_summary(checks), check_sections(checks));
}

std::string blockers_block(const pr::LocalPrDetail& detail) {
	const bool failed = detail.decision_state == "failed";
	return section(failed ? "審査失敗の理由" : "人間の判断が必要な理由",
		bullet_lines(detail.blockers, failed ? "審査失敗の理由は記録されていません。" : "判断待ちの理由はありません。"));
}

} // namespace

std::string decision_report_text(const TestForumCandidate& candidate) {
	const auto status = "状態: " + check_status_label(candidate.check_status, candidate.detail ? candidate.detail->decision_state : std::nullopt);
	if (!candidate.detail) return status + "\n\nRevisor の詳細を取得できませんでした。判定・マージリスク・登録チェックの結果は未取得です。";
	const auto& detail = *candidate.detail;
	std::vector<std::string> summary{status, "判定: " + detail.decision_label.value_or("未取得"), std::string("マージ可否: ") + (detail.mergeable ? "マージOK" : "保留"),
		"セキュリティスキャン: " + (detail.security_status && !detail.security_status->empty() ? security_status_label(*detail.security_status) : std::string("未取得"))};
	if (detail.auto_merge) {
		summary.push_back(std::string("自動マージ結果: ") + (detail.auto_merge->merged ? "マージ済み" : "見送り") + " — " +
			(detail.auto_merge->reason.empty() ? std::string("理由は記録されていません") : detail.auto_merge->reason));
	}
	std::vector<std::string> parts{join_lines(summary, "\n"), risk_block(detail), runtime_block(detail), checks_block(detail), blockers_block(detail)};
	if (detail.review_error && !detail.review_error->empty()) parts.push_back(section("審査エラー", {*detail.review_error}));
	return join_lines(parts, "\n\n");
}

} // namespace concordia::notify
