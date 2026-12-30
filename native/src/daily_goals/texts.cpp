// Domain: daily-goal-run
// @spec デイリーゴール (WM-2) / 流れ / 8. 4:00 の締切と日のまとめ
#include "daily_goals/texts.hpp"

#include "daily_goals/day.hpp"
#include "desk/policy.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>
#include <concepts>

namespace concordia::daily_goals {

namespace {

using lapilli::text::js_join;
using lapilli::text::js_slice;
using Lines = std::vector<std::string>;

constexpr long long kMessageLimit = 1900;
constexpr std::size_t kCardEvidence = 10;
constexpr std::size_t kCardTimeline = 12;
constexpr std::size_t kSummaryEvidence = 15;

const Lines& posting_guide() {
	static const Lines kGuide = {
		"その日の目標を 1 投稿 1 ゴールで書いてください。書いてほしいこと:",
		"- プロジェクト (略称でもフルネームでもよい)",
		"- ゴール (その日に達成すること)",
		"- 受入条件 (確認で照合できる形。例: 「PR がマージされ、Cc で反映を確認」)",
		"- 任意: 許可 (マージ / テスト / サービス操作 / 反映 のうち許すもの)、Actio task ID",
		"書式で書くと確実に読み取れます:",
		"```",
		"プロジェクト: Cc",
		"ゴール: …",
		"受入条件:",
		"- …",
		"許可: テスト",
		"task: <Actio task ID>",
		"```",
		"今日は目標を置かない場合は「目標なし」とだけ投稿してください (目標なしの日も問題ありません)。",
	};
	return kGuide;
}

void append(Lines& out, const Lines& more) { out.insert(out.end(), more.begin(), more.end()); }

//"<頭>1. 項目" の並び
Lines numbered(const std::string& indent, const Lines& items) {
	Lines out;
	for (std::size_t i = 0; i < items.size(); ++i) out.push_back(indent + std::to_string(i + 1) + ". " + items[i]);
	return out;
}

template <class T>
std::vector<T> last_of(const std::vector<T>& rows, std::size_t count) {
	return {rows.end() - static_cast<std::ptrdiff_t>(std::min(rows.size(), count)), rows.end()};
}

std::string hhmm(std::int64_t at) { return format_clock(wall_clock(at)); }

std::string status_label(const std::string& status) {
	if (status == "achieved") return "✅ 達成";
	if (status == "exhausted") return "🏁 やり切り";
	if (status == "stopped") return "⏹️ 停止";
	if (status == "deadline") return "⏰ 締切";
	if (status == "lost") return "⚠️ 喪失";
	return "👀 見守り中";
}

std::string result_label(const std::string& status) {
	if (status == "achieved") return "達成";
	if (status == "exhausted") return "やり切り";
	if (status == "stopped") return "停止";
	if (status == "deadline") return "締切";
	if (status == "lost") return "喪失";
	return status == "confirmed" ? "起動前" : "継続中";
}

std::string journal_label(const std::string& state) {
	if (state == "none") return "未記載 (記載待ち)";
	if (state == "intent") return "記載中";
	if (state == "unknown") return "結果を照合中";
	if (state == "written") return "記載済み";
	if (state == "unwritten") return "未記載 (再送します)";
	return "記載しない日";
}

std::string verdict_icon(const std::string& verdict) { return verdict == "on_track" ? "🟢" : verdict == "behind" ? "🟡" : "🔴"; }

std::string bold(std::string_view text) { return "**" + std::string(text) + "**"; }

//旧方式の「やり切り」の残り
Lines remaining_lines(const Goal& goal, std::string_view judgment_head, std::string_view doable_head) {
	Lines out;
	if (!goal.remaining.is_array()) return out;
	for (const auto& entry : goal.remaining) {
		const auto text = [&entry](const char* key) { return entry.value(key, Json("")).is_string() ? entry.value(key, std::string()) : std::string(); };
		if (text("class") == "unachievable") out.push_back("- 達成不能: " + text("item") + " — " + text("reason"));
		else out.push_back("- " + std::string(text("class") == "human_judgment" ? judgment_head : doable_head) + text("item"));
	}
	return out;
}

template <std::predicate<const Checkpoint&> F>
const Checkpoint* last_where(const std::vector<Checkpoint>& rows, F&& match) {
	const auto it = std::find_if(rows.rbegin(), rows.rend(), match);
	return it == rows.rend() ? nullptr : &*it;
}

//末尾に印を付け、1900 字 (UTF-16) に収める
std::string with_marker(const Lines& lines, const std::string& card_id) {
	const auto text = js_join(lines, "\n");
	const auto footer = "\n-# " + card_marker(card_id);
	const auto footer_length = static_cast<long long>(lapilli::text::js_length(footer));
	if (static_cast<long long>(lapilli::text::js_length(text)) + footer_length <= kMessageLimit) return text + footer;
	return js_slice(text, 0, kMessageLimit - footer_length - 2) + "…" + footer;
}

Json button_row(const std::string& custom_id, const std::string& label, int style) {
	return Json::array({Json{{"type", 1}, {"components", Json::array({Json{{"type", 2}, {"custom_id", custom_id}, {"label", label}, {"style", style}}})}}});
}

Json quiet_message(const std::string& content, Json components) {
	return Json{{"content", content}, {"components", std::move(components)}, {"allowed_mentions", Json{{"parse", Json::array()}}}};
}

Lines evidence_lines(const Checkpoint* last) {
	if (!last) return {"- まだ確認していません"};
	Lines out;
	for (const auto& item : last_of(last->evidence.items, kCardEvidence)) out.push_back("- " + item.summary);
	if (out.empty()) out.emplace_back("- (証跡なし)");
	if (!last->evidence.unavailable.empty()) out.push_back("- (未取得: " + js_join(last->evidence.unavailable, ", ") + ")");
	return out;
}

Lines judgment_lines(const Checkpoint* last) {
	if (!last) return {"- まだ判定していません"};
	if (last->kind == "judge_failed" || !last->judgment) {
		const auto reason = last->report.value_or("");
		return {"- " + hhmm(last->at) + " ❔ 判定できず" + (reason.empty() ? "" : " (" + js_slice(reason, 0, 200) + ")") + "。次の確認でまた試します"};
	}
	const auto& judgment = *last->judgment;
	Lines out{"- " + hhmm(last->at) + " の判定", verdict_icon(judgment.verdict) + " " + bold(verdict_label(judgment.verdict)) + " — " + judgment.reason};
	Lines items;
	for (const auto& entry : judgment.acceptance) {
		items.push_back(std::string(outlook_label(entry.outlook)) + ": " + entry.item + (entry.refs.empty() ? "" : " (" + js_join(entry.refs, ", ") + ")"));
	}
	append(out, numbered("", items));
	return out;
}

Lines header_lines(const GoalCardInput& input) {
	const auto& goal = input.goal;
	Lines out{"**ゴール**: " + goal.goal_text, "**受入条件**:"};
	append(out, numbered("", goal.acceptance));
	out.push_back("**Actio task**: " + describe_tasks(goal.task_ids));
	out.push_back("**許可範囲**: " + describe_permissions(goal.permissions));
	out.push_back("**登録**: <@" + goal.confirmed_by.user_id + "> の投稿");
	auto deadline = "**締切**: " + describe_deadline(goal.date, input.boundary);
	if (goal.active() && is_near_deadline(goal.date, input.now, input.boundary)) {
		const auto left = deadline_of(goal.date, input.boundary) - input.now;
		deadline += " — ⚠️ 締切まであと " + std::to_string((left + 59'999) / 60'000) + " 分";
	}
	out.push_back(deadline);
	return out;
}

Lines card_remaining(const Goal& goal) {
	if (goal.status == "exhausted") return remaining_lines(goal, "決めてほしい点: ", "");
	if (goal.status == "lost") return {"- 旧方式の専用セッションを喪失しました"};
	Lines out;
	if (goal.status == "deadline") {
		for (const auto& item : goal.acceptance) {
			if (goal.refs_of(item).empty()) out.push_back("- 締切までに証跡の無い受入条件: " + item);
		}
	}
	return out;
}

//---- 日のまとめの節

Lines goal_section(const SummaryGoal& input) {
	const auto& goal = input.goal;
	Lines out{"### " + goal.project + " — " + goal.goal_text, "- 結果: " + bold(result_label(goal.status)), "#### 受入条件"};
	Lines left = remaining_lines(goal, "人間に決めてほしい点: ", "残り: ");
	for (const auto& item : goal.acceptance) {
		const auto refs = goal.refs_of(item);
		const bool reached = goal.status == "achieved" || !refs.empty();
		out.push_back(std::string(reached ? "- ✅ 到達: " : "- ⬜ 未到達: ") + item + (refs.empty() ? "" : " (" + js_join(refs, ", ") + ")"));
		if (!reached) left.push_back("- 未到達の受入条件: " + item);
	}
	out.emplace_back("#### 証跡 (Cc が確認したもの)");
	for (const auto& item : last_of(input.evidence, kSummaryEvidence)) out.push_back("- " + item.summary + " (`" + item.key + "`)");
	if (input.evidence.empty()) out.emplace_back("- なし");
	if (!goal.task_ids.empty()) out.push_back("- Actio task: " + describe_tasks(goal.task_ids));
	out.emplace_back("#### 最後の判定");
	if (input.last_judgment) {
		out.push_back("- " + std::string(verdict_label(input.last_judgment->verdict)) + ": " + input.last_judgment->reason);
		for (const auto& entry : input.last_judgment->acceptance) out.push_back("  - " + std::string(outlook_label(entry.outlook)) + ": " + entry.item);
	} else {
		out.emplace_back("- なし");
	}
	out.emplace_back("#### 残り");
	append(out, left.empty() ? Lines{"- なし"} : left);
	return out;
}

Lines draft_section(const std::vector<Draft>& drafts) {
	Lines out{"## 未定義のまま締切 (登録されなかった投稿)"};
	for (const auto& draft : drafts) {
		const auto head = js_slice(desk::js_collapse_spaces(draft.text_parts.empty() ? "" : draft.text_parts.front()), 0, 120);
		Lines missing;
		for (const auto& field : draft.missing) missing.emplace_back(field_label(field));
		out.push_back("- 「" + head + "」 — 足りなかった項目: " + (missing.empty() ? "(不明)" : js_join(missing, " / ")));
	}
	return out;
}

//"達成 2 / 締切 1" (出た順)
std::string result_counts(const std::vector<SummaryGoal>& goals) {
	std::vector<std::pair<std::string, int>> counts;
	for (const auto& entry : goals) {
		const auto label = result_label(entry.goal.status);
		const auto it = std::find_if(counts.begin(), counts.end(), [&](const auto& pair) { return pair.first == label; });
		if (it == counts.end()) counts.emplace_back(label, 1);
		else ++it->second;
	}
	Lines parts;
	for (const auto& [label, count] : counts) parts.push_back(label + " " + std::to_string(count));
	return js_join(parts, " / ");
}

} // namespace

std::string channel_topic() {
	return "その日の目標を投稿するとデイリーゴールとして登録します (1 投稿 1 ゴール: プロジェクト / ゴール / 受入条件 / 任意で許可・Actio task)。目標が無い日は「目標なし」と投稿。締切は翌朝 4:00。";
}

std::string reading_wait_reply(const std::string& notice) {
	Lines out{"読み取りを待っています。" + notice, "このスレッドに書式で書けば、待たずに登録できます。", ""};
	append(out, posting_guide());
	return js_join(out, "\n");
}

std::string draft_reply(const DraftReplyInput& input) {
	if (input.failure && !input.failure->empty()) {
		Lines out{"投稿の読み取りに失敗しました (" + *input.failure + ")。推測では登録しません。", "このスレッドで書式どおりに書き直すか、元の投稿を編集してください。", ""};
		append(out, posting_guide());
		return js_join(out, "\n");
	}
	Lines read;
	if (const auto& extracted = input.extracted) {
		if (input.project) read.push_back("- プロジェクト: " + *input.project);
		else if (extracted->project) read.push_back("- プロジェクト: 「" + *extracted->project + "」 (登録済みのプロジェクトとして一意に決まりません)");
		if (extracted->goal_text) read.push_back("- ゴール: 「" + *extracted->goal_text + "」");
		if (!extracted->acceptance.empty()) {
			read.emplace_back("- 受入条件:");
			append(read, numbered("  ", extracted->acceptance));
		}
	}
	Lines out{"まだ登録していません。", read.empty() ? "読み取れた項目はありません。" : "読み取れたこと:"};
	append(out, read);
	out.emplace_back("足りないこと:");
	for (const auto& field : input.missing) out.push_back("- " + std::string(field_label(field)));
	const bool ask = std::find(input.missing.begin(), input.missing.end(), "acceptance") != input.missing.end();
	out.push_back(std::string(ask ? "何がそろったら達成としますか? " : "") + "このスレッドで返信するか、元の投稿を編集してください。");
	return js_join(out, "\n");
}

std::string registered_reply(const Goal& goal, const std::vector<Permission>& dropped, const std::string& deadline, bool near_deadline) {
	Lines out{"デイリーゴールとして登録しました (" + goal.id + ")。1 時間ごとに進み具合を確認し、芳しくないときはこのスレッドでお知らせします。", "- プロジェクト: " + goal.project,
		"- ゴール: " + goal.goal_text, "- 受入条件:"};
	append(out, numbered("  ", goal.acceptance));
	out.push_back("- 許可: " + describe_permissions(goal.permissions));
	if (!goal.task_ids.empty()) out.push_back("- Actio task: " + describe_tasks(goal.task_ids));
	out.push_back("- 締切: " + goal.date + " の業務日 (" + deadline + ")" + (near_deadline ? " — 締切まで 30 分を切っています" : ""));
	if (!dropped.empty()) {
		Lines labels;
		for (const auto key : dropped) labels.emplace_back(kPermissionLabels[key]);
		out.push_back("投稿者の権限を超えるため、" + js_join(labels, "・") + " の許可は不可にしました (管理職以上が必要です)。");
	}
	out.emplace_back("読み違いがあれば、カードの停止ボタンで止めて投稿し直してください (登録済みのゴールは書き換えません)。");
	return js_join(out, "\n");
}

std::string no_goal_reply(const std::string& date) { return date + " は「目標なし」として記録しました。今日の 9:00 の通知とまとめの記載は行いません。"; }

std::string card_marker(const std::string& card_id) { return "daily-goal-card:" + card_id; }

Json goal_card(const std::string& card_id, const GoalCardInput& input) {
	const auto& goal = input.goal;
	Lines out{"## デイリーゴール " + goal.date + " / " + goal.project + " — " + status_label(goal.status)};
	append(out, header_lines(input));
	out.emplace_back("### 証跡 (Cc が確認したもの)");
	append(out, evidence_lines(last_where(input.checkpoints, [](const Checkpoint& cp) { return cp.kind != "skipped_waiting"; })));
	out.emplace_back("### 判定");
	append(out, judgment_lines(last_where(input.checkpoints, [](const Checkpoint& cp) { return cp.kind == "judgment" || cp.kind == "judge_failed"; })));
	if (const auto remaining = card_remaining(goal); !remaining.empty()) {
		out.emplace_back("### 残り");
		append(out, remaining);
	}
	out.emplace_back("### タイムライン");
	for (const auto& entry : last_of(input.timeline, kCardTimeline)) out.push_back("- " + hhmm(entry.at) + " " + entry.text);
	if (input.timeline.empty()) out.emplace_back("- (まだありません)");
	return quiet_message(with_marker(out, card_id), goal.active() ? button_row(std::string(kStopPrefix) + goal.id, "停止する", 4) : Json::array());
}

Json reminder_card(const std::string& card_id, const std::string& date) {
	Lines out{"## デイリーゴール " + date + " — 目標がまだありません", date + " のデイリーゴールがまだありません。"};
	append(out, posting_guide());
	return quiet_message(with_marker(out, card_id), Json::array());
}

Json day_summary_card(const std::string& card_id, const Day& day, const std::vector<Goal>& goals) {
	const auto& date = day.business_date;
	Lines out{"## デイリーゴール " + date + " のまとめ"};
	if (goals.empty()) out.emplace_back("ゴールは登録されませんでした (未定義のまま締切の投稿だけ)。");
	else out.push_back("ゴール " + std::to_string(goals.size()) + " 件:");
	for (const auto& goal : goals) out.push_back("- " + result_label(goal.status) + ": " + goal.project + " — " + goal.goal_text);
	const auto link = [](const std::optional<std::string>& url) { return url ? " " + *url : std::string(); };
	out.emplace_back("**記載**:");
	out.push_back("- Memoria 日記 " + date + " の「デイリーゴール」節: " + journal_label(day.diary_state) + link(day.diary_url));
	out.push_back("- ノート「" + day.summary_title.value_or("デイリーゴール " + date) + "」: " + journal_label(day.note_state) + link(day.note_url));
	if (day.error && (day.diary_state != "written" || day.note_state != "written")) out.push_back("-# " + js_slice(*day.error, 0, 200));
	return quiet_message(with_marker(out, card_id), day.close_state == "skipped" ? Json::array() : button_row(std::string(kResendPrefix) + date, "日記・ノートへ再送", 2));
}

std::string alert_text(const Goal& goal, const Judgment& judgment, std::string_view kind) {
	const auto label = bold(verdict_label(judgment.verdict));
	const auto head = "デイリーゴール「" + goal.goal_text + "」";
	Lines out{kind == "repeat" ? head + "は 3 時間以上 " + label + " が続いています。" : head + "の進み具合が " + label + " です。", "理由: " + judgment.reason};
	Lines risky;
	for (const auto& entry : judgment.acceptance) {
		if (entry.outlook == "at_risk" || entry.outlook == "unlikely") risky.push_back("- " + std::string(outlook_label(entry.outlook)) + ": " + entry.item);
	}
	if (!risky.empty()) out.emplace_back("危うい受入条件:");
	append(out, risky);
	out.emplace_back("詳しくはカードを見てください。止める場合はカードの停止ボタンを押してください。");
	return js_join(out, "\n");
}

namespace {

//<@123> と @everyone の @ の後ろに見えない字を入れて、文の中のメンションを動かなくする
std::string neutralize_mentions(const std::string& text) {
	constexpr std::string_view kZeroWidth = "\xE2\x80\x8B";
	std::string out;
	for (std::size_t i = 0; i < text.size(); ++i) {
		out += text[i];
		if (text[i] != '@') continue;
		const auto rest = std::string_view(text).substr(i + 1);
		bool mention = rest.starts_with("everyone") || rest.starts_with("here");
		if (!mention && i > 0 && text[i - 1] == '<') {
			std::size_t at = !rest.empty() && (rest[0] == '!' || rest[0] == '&') ? 1 : 0;
			const auto first = at;
			while (at < rest.size() && rest[at] >= '0' && rest[at] <= '9') ++at;
			mention = at > first && at < rest.size() && rest[at] == '>';
		}
		if (mention) out += kZeroWidth;
	}
	return out;
}

} // namespace

Json alert_message(const std::string& user_id, const std::string& text) {
	return Json{{"content", js_slice("<@" + user_id + "> " + neutralize_mentions(text), 0, kMessageLimit)},
		{"allowed_mentions", Json{{"parse", Json::array()}, {"users", Json::array({user_id})}, {"replied_user", false}}}};
}

std::optional<Summary> day_summary(const std::string& date, const std::vector<SummaryGoal>& goals, const std::vector<Draft>& drafts, bool no_goal) {
	if (goals.empty() && (no_goal || drafts.empty())) return std::nullopt;
	Summary out{"デイリーゴール " + date, ""};
	Lines lines{"# " + out.title};
	if (goals.empty()) {
		append(lines, {"ゴールは登録されませんでした。", ""});
		append(lines, draft_section(drafts));
		out.markdown = js_join(lines, "\n");
		return out;
	}
	lines.push_back("- ゴール: " + std::to_string(goals.size()) + " 件 (" + result_counts(goals) + ")");
	Lines merged;
	for (const auto& entry : goals) {
		for (const auto& item : entry.evidence) {
			if (item.kind == "pr" && item.key.ends_with(":merged")) merged.push_back("- " + item.summary + " (`" + item.key + "`)");
		}
	}
	lines.emplace_back("## マージされた PR");
	append(lines, merged.empty() ? Lines{"- なし"} : distinct(merged));
	lines.emplace_back("## ゴールごとの結果");
	for (const auto& entry : goals) {
		append(lines, goal_section(entry));
		lines.emplace_back("");
	}
	if (!drafts.empty()) append(lines, draft_section(drafts));
	out.markdown = lapilli::text::js_trim(js_join(lines, "\n"));
	return out;
}

} // namespace concordia::daily_goals
