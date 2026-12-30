// Domain: director-patrol
// Director の状態の判定。説明は patrol.hpp。
#include "director/patrol.hpp"

#include "taskflow/collation.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <map>
#include <set>

namespace concordia::director {

namespace {

constexpr std::size_t kMaxActivePerTeam = 1;
constexpr std::size_t kContentLimit = 2000;

bool launchable(const Json& step) { return step.at("kind") == Json("delegate") || step.at("kind") == Json("implement"); }
bool is(const Json& step, const char* status) { return step.at("status") == Json(status); }
bool closed(const Json& step) { return is(step, "completed") || is(step, "cancelled"); }

void by_sequence(std::vector<Json>& steps) {
	std::stable_sort(steps.begin(), steps.end(), [](const Json& a, const Json& b) { return a.at("sequence").get<std::int64_t>() < b.at("sequence").get<std::int64_t>(); });
}

//空白の並びを 1 つにして詰める
std::string trimmed(const Json& value, std::size_t limit) {
	std::string flat;
	bool gap = false;
	const auto text = value.is_string() ? value.get<std::string>() : std::string();
	for (std::size_t at = 0; at < text.size();) {
		const auto lead = static_cast<unsigned char>(text[at]);
		const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
		const auto letter = text.substr(at, length);
		at += length;
		if (lapilli::text::js_trim(letter).empty()) {
			gap = true;
			continue;
		}
		if (gap && !flat.empty()) flat += ' ';
		gap = false;
		flat += letter;
	}
	return lapilli::text::js_length(flat) > limit ? lapilli::text::js_slice(flat, 0, static_cast<long long>(limit) - 1) + "…" : flat;
}
std::string title_of(const Json& step) { return trimmed(step.at("title") == Json("") ? step.at("kind") : step.at("title"), 60); }

} // namespace

const Json* next_executable(const std::vector<Json>& steps) {
	std::vector<const Json*> ordered;
	for (const auto& step : steps) ordered.push_back(&step);
	std::stable_sort(ordered.begin(), ordered.end(), [](const Json* a, const Json* b) { return a->at("sequence").get<std::int64_t>() < b->at("sequence").get<std::int64_t>(); });
	for (const auto* step : ordered) {
		if (closed(*step)) continue;
		return is(*step, "pending") && launchable(*step) && step->at("delegation_run_id").is_null() ? step : nullptr;
	}
	return nullptr;
}

std::vector<Json> plan_patrol(const std::vector<CaseView>& cases, const std::function<std::optional<std::string>(const std::string&)>& find_run) {
	std::vector<Json> advances;
	std::vector<Json> escalations;
	std::set<std::string> completed;
	std::size_t active = 0;
	for (const auto& view : cases) {
		for (const auto& step : view.steps) {
			if (!is(step, "active")) continue;
			const auto run_id = step.at("delegation_run_id").is_string() ? step.at("delegation_run_id").get<std::string>() : std::string();
			if (!launchable(step) || run_id.empty()) {
				++active;
				continue;
			}
			const auto status = find_run(run_id);
			if (status == "completed") {
				advances.push_back(Json{{"type", "advance"}, {"caseId", step.at("case_id")}, {"stepId", step.at("id")}});
				completed.insert(step.at("id").get<std::string>());
				continue;
			}
			if (status && *status != "failed" && *status != "spawn_failed") {
				++active;
				continue;
			}
			const auto title = step.at("title").get<std::string>();
			advances.push_back(Json{{"type", "block"}, {"caseId", step.at("case_id")}, {"stepId", step.at("id")}, {"note", "delegation run " + run_id + " " + status.value_or("not found")}});
			//run の失敗の文は秘密やパスを含みうるので写さない
			escalations.push_back(Json{{"type", "escalate"}, {"caseId", step.at("case_id")}, {"reason", status ? "run-failed" : "run-missing"}, {"stepId", step.at("id")},
				{"detail", status ? "step「" + title + "」の委託 run (" + run_id + ") が " + *status + " で終わりました。詳細は内部の run 記録を確認してください。"
								  : "step「" + title + "」の委託 run (" + run_id + ") が見つかりません。"}});
		}
	}

	std::vector<const CaseView*> ordered;
	for (const auto& view : cases) ordered.push_back(&view);
	std::stable_sort(ordered.begin(), ordered.end(), [](const CaseView* a, const CaseView* b) {
		const auto left = a->row.at("created_at").get<std::int64_t>();
		const auto right = b->row.at("created_at").get<std::int64_t>();
		return left != right ? left < right : taskflow::locale_compare(a->row.at("id").get_ref<const std::string&>(), b->row.at("id").get_ref<const std::string&>()) < 0;
	});
	std::vector<Json> launches;
	for (const auto* view : ordered) {
		if (!launches.empty() || active >= kMaxActivePerTeam) break;	//1 回に 1 件まで
		auto steps = view->steps;
		for (auto& step : steps) {
			if (completed.contains(step.at("id").get<std::string>())) step["status"] = "completed";
		}
		const auto* candidate = next_executable(steps);
		if (!candidate) continue;
		const auto launched = std::count_if(steps.begin(), steps.end(), [](const Json& step) { return !step.at("delegation_run_id").is_null(); });
		if (launched >= kMaxRunsPerCase) {
			escalations.push_back(Json{{"type", "escalate"}, {"caseId", view->row.at("id")}, {"reason", "budget-exhausted"},
				{"detail", "case「" + view->row.at("title").get<std::string>() + "」は起動済み run が予算 (" + std::to_string(kMaxRunsPerCase) + ") に達しています。予算の引き上げか case の整理が必要です。"}});
			continue;
		}
		launches.push_back(Json{{"type", "launch"}, {"caseId", view->row.at("id")}, {"stepId", candidate->at("id")}});
	}
	advances.insert(advances.end(), launches.begin(), launches.end());
	advances.insert(advances.end(), escalations.begin(), escalations.end());
	return advances;
}

Stall judge_stall(const std::vector<Json>& steps, std::int64_t ticks) {
	const bool open = std::any_of(steps.begin(), steps.end(), [](const Json& step) { return !closed(step); });
	const bool active = std::any_of(steps.begin(), steps.end(), [](const Json& step) { return is(step, "active"); });
	if (!open || active || next_executable(steps)) return {};
	return {ticks + 1 >= kStallTicks, ticks + 1};
}

std::string status_card(const Json& row, std::vector<Json> steps) {
	static const std::map<std::string, std::pair<const char*, const char*>> kStatus = {
		{"pending", {"・", "待ち"}}, {"active", {"▶", "進行中"}}, {"completed", {"✓", "完了"}}, {"blocked", {"■", "止まっている"}}, {"cancelled", {"×", "取り消し"}}};
	by_sequence(steps);
	const auto first = [&steps](const char* status) {
		const auto it = std::find_if(steps.begin(), steps.end(), [status](const Json& step) { return is(step, status); });
		return it == steps.end() ? nullptr : &*it;
	};
	const auto* blocked = first("blocked");
	const auto* active = first("active");
	const auto done = static_cast<std::size_t>(std::count_if(steps.begin(), steps.end(), [](const Json& step) { return is(step, "completed"); }));
	const auto headline = blocked ? "■ 止まっています: " + title_of(*blocked)
		: active				  ? "▶ 進行中: " + title_of(*active)
		: !steps.empty() && done == steps.size() ? std::string("✓ 全工程が完了")
												 : std::string("・着手待ち");
	const auto head = "**" + trimmed(row.at("title"), 80) + "**\n" + headline + "  (" + std::to_string(done) + "/" + std::to_string(steps.size()) + " 完了)";

	struct Line {
		std::string text;
		bool focus = false;	//止まっている (無ければ進行中の) 工程。長くても残す
	};
	std::vector<Line> lines;
	const auto* focus = blocked ? blocked : active;
	for (const auto& step : steps) {
		const auto& [mark, label] = kStatus.at(step.at("status").get<std::string>());
		const auto note = is(step, "blocked") && step.at("handoff_note").is_string() && step.at("handoff_note") != Json("") ? " — " + trimmed(step.at("handoff_note"), 100) : "";
		lines.push_back({std::string(mark) + " " + title_of(step) + " [" + label + "]" + note, focus && focus->at("id") == step.at("id")});
	}
	const auto content = [&](std::size_t omitted) {
		auto out = head;
		for (const auto& line : lines) out += "\n" + line.text;
		return omitted > 0 ? out + "\n… " + std::to_string(omitted) + " 工程を省略" : out;
	};
	for (std::size_t omitted = 0;; ++omitted) {
		auto out = content(omitted);
		if (lapilli::text::js_length(out) <= kContentLimit) return out;
		const auto last = std::find_if(lines.rbegin(), lines.rend(), [](const Line& line) { return !line.focus; });
		if (last == lines.rend()) return out;
		lines.erase(std::next(last).base());
	}
}

} // namespace concordia::director
