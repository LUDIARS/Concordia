// Domain: governance
#include "proposals/domain.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::proposals {

using lapilli::text::js_length;
using lapilli::text::js_trim;

namespace {

constexpr std::size_t kShortMax = 256;
constexpr std::size_t kTitleMax = 400;
constexpr std::size_t kBodyMax = 7000;	//受け手へ渡す文の上限 (8000) に、題名と工程の説明を足しても収まる長さ。TS 版は 32000
constexpr std::size_t kNoteMax = 4000;
constexpr std::int64_t kDefaultDays = 7;

//JS の String(value)
std::string js_string(const Json* value) {
	if (!value) return "undefined";
	if (value->is_string()) return value->get<std::string>();
	if (value->is_object()) return "[object Object]";
	if (!value->is_array()) return lapilli::json::stringify(*value);
	std::vector<std::string> items;
	for (const auto& item : *value) items.push_back(item.is_null() ? "" : js_string(&item));
	return lapilli::text::js_join(items, ",");
}

std::optional<std::string> short_field(const char* name, const Json* raw) {
	if (!raw || raw->is_null()) return std::nullopt;
	if (!raw->is_string()) throw invalid_input(std::string(name) + " must be a string or null");
	auto text = js_trim(raw->get<std::string>());
	if (text.empty()) return std::nullopt;
	if (js_length(text) > kShortMax || has_control_char(text)) throw invalid_input(std::string(name) + " is invalid");
	return text;
}
void trim_short(const char* name, std::optional<std::string>& value) {
	if (!value) return;
	const Json raw = *value;
	value = short_field(name, &raw);
}
void trim_required(const char* name, std::string& value, std::size_t max) {
	value = js_trim(value);
	if (value.empty() || js_length(value) > max) throw invalid_input(std::string(name) + " is invalid");
}

const Json* field(const Json& body, const char* name) {
	const auto it = body.find(name);
	return it == body.end() ? nullptr : &*it;
}

std::string stage_label(std::string_view stage) { return stage == "design" ? "設計" : stage == "implement" ? "実装" : "反証"; }

std::string labels_of(const std::vector<std::string>& picked) {
	std::vector<std::string> labels;
	for (const auto& stage : picked) labels.push_back(stage_label(stage));
	return lapilli::text::js_join(labels, "・");
}

std::string stage_section(const std::string& stage, bool included) {
	const auto head = "### " + stage_label(stage) + (included ? ": 実施する\n" : ": やらない\n");
	if (stage == "design") {
		return head + (included ? "- 司令塔が仕様書を書く・直す。コードは変えない。\n"
								  "- 終わりの形: 仕様書の変更 (作業ブランチ) と、決めきれなかった点の一覧。"
								: "- 設計工程はやらない。既にある仕様と依頼本文をそのまま後続工程の入力にする。");
	}
	if (stage == "implement") {
		return head + (included ? "- 司令塔が実行部隊 (Codex) へ委託し、仕様どおりに作らせる。\n"
								  "- 終わりの形: Revisor への local PR。"
								: "- 実装工程はやらない。コードの実装や実装 PR の作成は行わない (設計だけなら仕様書で止め、反証だけなら既存のブランチや PR を対象にする)。");
	}
	return head + (included ? "- 実装したセッションとは別のセッションとして司令塔側 (Claude / Neon) が成果を壊しに行く (仕様と違う動き・通らない入力・抜けたテストを探す)。\n"
							  "- dots と Astra には任せない。\n"
							  "- 終わりの形: 反証あり (再現手順つき) または反証なし (試した内容つき)。\n"
							  "- 反証ありのときは司令塔が実装へ差し戻す。差し戻しは最大 2 回まで。2 回を超えても解消しない場合は人間の判断カードにする。"
							: "- 反証工程はやらない。反証セッションは起動せず、実装の PR をそのまま提出して終わる。");
}

} // namespace

ProposalError invalid_input(const std::string& message) { return {400, Json{{"error", "invalid_launch_proposal_input"}, {"message", message}}}; }
ProposalError not_found() { return {404, Json{{"error", "launch_proposal_not_found"}}}; }
ProposalError state_conflict(const std::string& state) { return {409, Json{{"error", "launch_proposal_state_conflict"}, {"state", state}}}; }

const std::vector<std::string>& kinds() {
	static const std::vector<std::string> kKinds = {"owner-task", "kaizen-fix", "agent-request"};
	return kKinds;
}
const std::vector<std::string>& states() {
	static const std::vector<std::string> kStates = {"pending", "site_pending", "approved", "launched", "launch_failed", "dismissed", "expired"};
	return kStates;
}
const std::vector<std::string>& stages() {
	static const std::vector<std::string> kStages = {"design", "implement", "refute"};
	return kStages;
}
const std::vector<std::string>& commanders() {
	static const std::vector<std::string> kCommanders = {"claude", "neon"};
	return kCommanders;
}
bool contains(const std::vector<std::string>& values, std::string_view value) { return std::find(values.begin(), values.end(), value) != values.end(); }

bool has_control_char(std::string_view text) {
	return std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

std::vector<std::string> validate_stages(const Json* raw) {
	if (!raw || !raw->is_array()) throw invalid_input("stages must be an array of stage names");
	if (raw->empty()) throw invalid_input("at least one stage (design, implement, refute) is required");
	for (const auto& entry : *raw) {
		if (!entry.is_string() || !contains(stages(), entry.get<std::string>())) throw invalid_input("unknown launch stage: " + js_string(&entry));
	}
	std::vector<std::string> picked;
	for (const auto& stage : stages()) {
		if (std::find(raw->begin(), raw->end(), Json(stage)) != raw->end()) picked.push_back(stage);
	}
	return picked;
}

std::string validate_commander(const Json* raw) {
	if (raw && raw->is_string() && contains(commanders(), raw->get<std::string>())) return raw->get<std::string>();
	throw invalid_input("unknown commander: " + js_string(raw) + " (expected claude or neon)");
}

std::optional<std::string> site_of_target(std::string_view target) {
	constexpr std::string_view kPrefix = "site:";
	if (!target.starts_with(kPrefix)) return std::nullopt;
	const auto id = target.substr(kPrefix.size());
	const auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
	if (id.size() < 2 || id.size() > 64 || !alnum(id.front())) return std::nullopt;
	if (!std::all_of(id.begin(), id.end(), [&](char c) { return alnum(c) || c == '-'; })) return std::nullopt;
	return std::string(id);
}

std::string validate_target(const Json* raw) {
	if (!raw || raw->is_null() || *raw == Json("")) return std::string(kLocalTarget);
	const auto text = raw->is_string() ? raw->get<std::string>() : std::string();
	if (text == kLocalTarget || site_of_target(text)) return text;
	throw invalid_input("unsupported launch target: " + js_string(raw) + " (expected hq-pc or site:<site_id>)");
}

std::optional<std::string> normalize_text(const char* name, const Json* raw, std::size_t max) {
	if (!raw || raw->is_null()) return std::nullopt;
	if (!raw->is_string()) throw invalid_input(std::string(name) + " must be a string");
	auto text = js_trim(raw->get<std::string>());
	if (text.empty()) return std::nullopt;
	if (js_length(text) > max) throw invalid_input(std::string(name) + " exceeds max length (" + std::to_string(max) + ")");
	return text;
}

std::int64_t expire_days(const std::optional<std::string>& raw) {
	//Number.parseInt: 頭の数字だけを読む
	const auto text = js_trim(raw.value_or(""));
	std::int64_t days = 0;
	std::size_t at = !text.empty() && text.front() == '+' ? 1 : 0;
	for (; at < text.size() && text[at] >= '0' && text[at] <= '9' && days <= 90; ++at) days = days * 10 + (text[at] - '0');
	return days >= 1 && days <= 90 ? days : kDefaultDays;
}

Draft normalize_draft(Draft draft) {
	if (!contains(kinds(), draft.kind)) throw invalid_input("unsupported proposal kind: " + draft.kind);
	trim_required("sourceKey", draft.source_key, kShortMax);
	if (has_control_char(draft.source_key)) throw invalid_input("sourceKey is invalid");
	trim_required("title", draft.title, kTitleMax);
	trim_required("body", draft.body, kBodyMax);
	trim_short("project", draft.project);
	trim_short("taskReference", draft.task_reference);
	trim_short("preferredTarget", draft.preferred_target);
	trim_short("originRef", draft.origin_ref);
	trim_short("issuer", draft.issuer);
	return draft;
}

RunRequest normalize_run(const Json& body) {
	RunRequest out;
	const auto* picked = field(body, "stages");
	out.stages = picked ? validate_stages(picked) : stages();
	out.commander = validate_commander(field(body, "commander"));
	out.target = validate_target(field(body, "target"));
	out.note = normalize_text("note", field(body, "note"), kNoteMax);
	out.request_id = short_field("requestId", field(body, "request_id"));
	return out;
}

RunTransition run_transition(std::string_view state) {
	if (state == "approved" || state == "launched") return RunTransition::replay;
	return state == "pending" || state == "launch_failed" ? RunTransition::launch : RunTransition::conflict;
}

std::string commander_prompt(const std::vector<std::string>& picked, const Json& proposal) {
	std::vector<std::string> excluded;
	for (const auto& stage : stages()) {
		if (!contains(picked, stage)) excluded.push_back(stage);
	}
	const auto text = [&](const char* name) { return js_trim(org::text_of(proposal, name).value_or("")); };
	const auto project = text("project");
	std::vector<std::string> lines = {"# 司令塔への依頼", "", "- 題名: " + text("title"), "- プロジェクト: " + (project.empty() ? "未指定" : project)};
	if (const auto reference = text("task_reference"); !reference.empty()) lines.push_back("- タスク参照: " + reference);
	lines.push_back("- 実施する工程: " + labels_of(picked));
	lines.push_back("- 行わない工程: " + (excluded.empty() ? "なし" : labels_of(excluded)));
	lines.insert(lines.end(), {"", "## 依頼本文", text("body")});
	if (const auto note = text("run_note"); !note.empty()) lines.insert(lines.end(), {"", "## 追加の指示", note});
	lines.insert(lines.end(), {"", "## 工程の進め方"});
	for (const auto& stage : stages()) lines.insert(lines.end(), {"", stage_section(stage, contains(picked, stage))});
	lines.insert(lines.end(), {"", "## 進捗の記録", "- 工程ごとの進み具合は既存のプランと進捗に記録する。"});
	return lapilli::text::js_join(lines, "\n");
}

} // namespace concordia::proposals
