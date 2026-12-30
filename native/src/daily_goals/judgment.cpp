// Domain: daily-goal-run
// @spec デイリーゴール (WM-2) / 流れ / 4. 1 時間ごとのワンショット確認
#include "daily_goals/judgment.hpp"

#include "desk/policy.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::daily_goals {

namespace {

constexpr long long kReasonLimit = 300;
constexpr std::int64_t kRealertMs = 3 * 60 * 60'000;

const Json* field(const Json& value, const char* key) {
	if (!value.is_object()) return nullptr;
	const auto it = value.find(key);
	return it == value.end() ? nullptr : &*it;
}

//1 から始まる番号 → 添字
std::optional<std::size_t> index_of(const Json* raw, std::size_t count) {
	if (!raw || !raw->is_number()) return std::nullopt;
	const auto value = raw->get<double>();
	if (std::floor(value) != value || value < 1 || value > static_cast<double>(count)) return std::nullopt;
	return static_cast<std::size_t>(value) - 1;
}

} // namespace

std::optional<Judgment> normalize_judgment(const Json& raw, const std::vector<std::string>& acceptance, const Evidence& evidence) {
	const auto* verdict = field(raw, "verdict");
	if (!verdict || !verdict->is_string() || !is_verdict(verdict->get<std::string>())) return std::nullopt;
	Judgment out;
	out.verdict = verdict->get<std::string>();
	if (const auto* reason = field(raw, "reason"); reason && reason->is_string()) {
		out.reason = lapilli::text::js_slice(lapilli::text::js_trim(desk::js_collapse_spaces(reason->get<std::string>())), 0, kReasonLimit);
	}
	if (out.reason.empty()) out.reason = "(理由なし)";
	//判定が触れなかった条件は「危うい」
	for (const auto& item : acceptance) out.acceptance.push_back({item, "at_risk", {}});
	std::vector<bool> judged(acceptance.size(), false);
	if (const auto* rows = field(raw, "acceptance"); rows && rows->is_array()) {
		for (const auto& row : *rows) {
			const auto index = index_of(field(row, "index"), acceptance.size());
			if (!index || judged[*index]) continue;
			judged[*index] = true;
			auto& entry = out.acceptance[*index];
			if (const auto* outlook = field(row, "outlook"); outlook && outlook->is_string() && is_outlook(outlook->get<std::string>())) entry.outlook = outlook->get<std::string>();
			if (const auto* refs = field(row, "refs")) {
				for (const auto& ref : distinct(strings_from(*refs))) {
					if (evidence.has(ref)) entry.refs.push_back(ref);
				}
			}
			if (entry.outlook == "reached" && entry.refs.empty()) entry.outlook = "likely";
		}
	}
	return out;
}

Reached reached_by(const std::vector<std::string>& acceptance, const Judgment& judgment) {
	Reached out;
	for (const auto& entry : judgment.acceptance) out.progress[entry.item] = entry.outlook == "reached" ? entry.refs : std::vector<std::string>{};
	out.reached = !acceptance.empty() && std::all_of(acceptance.begin(), acceptance.end(), [&](const std::string& item) {
		return out.progress.contains(item) && !out.progress.at(item).empty();
	});
	return out;
}

bool is_checkpoint_due(const Goal& goal, const std::optional<std::int64_t>& last_at, std::int64_t now, std::int64_t minutes) {
	return goal.active() && now - last_at.value_or(goal.confirmed_at) >= std::max<std::int64_t>(1, minutes) * 60'000;
}

AlertDecision decide_alert(const AlertState& state, std::string_view verdict, std::int64_t now) {
	if (verdict != "behind" && verdict != "stalled") return {std::nullopt, {}};
	if (!state.streak_since) return {"first", {now, 1}};
	if (state.count == 1 && now - *state.streak_since >= kRealertMs) return {"repeat", {state.streak_since, 2}};
	return {std::nullopt, state};
}

} // namespace concordia::daily_goals
