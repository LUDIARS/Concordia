// Domain: ana-engine
#include "ana/surface/board_monad.hpp"

#include "ana/engine/engine.hpp"
#include "ana/surface/cards.hpp"
#include "ana/surface/explain.hpp"
#include "shared/text.hpp"

#include <algorithm>
#include <map>
#include <string_view>

namespace concordia::ana::surface::monad {

using control_cards::CardKind;
using control_cards::CardSourceItem;

namespace {

constexpr std::size_t kActionLetters = 800;	//cards.cpp と同じ

bool moving(const Run& run) { return run.status == RunStatus::running || run.status == RunStatus::cancelling; }

//相手の印が、自分の見た所より新しい行
std::vector<Row> newer(const std::vector<Mark>& changed_at, Mark seen) {
	std::vector<Row> out;
	for (Row row = 0; row < changed_at.size(); ++row) {
		if (changed_at[row] > seen) out.push_back(row);
	}
	return out;
}

//人に見える所が同じか (runtime.cpp の same_item と同じ)
bool same_item(const std::optional<CardSourceItem>& a, const std::optional<CardSourceItem>& b) {
	if (!a || !b) return !a && !b;
	return a->source_kind == b->source_kind && a->source_key == b->source_key && a->summary == b->summary && a->human_action == b->human_action;
}

std::optional<CardSourceItem> item_of(const RunSeen& seen, std::uint8_t what, const Site& site) {
	const auto* state = seen.state();
	if (!seen.work || state == nullptr || (what & (kAnswer | kNeedsPerson)) == 0) return std::nullopt;
	//1 つ前の値を見る回りでは、待ちが実行より 1 回古い。判断がもう無い事があり、待ちが追いつく次の回に直る
	if ((what & kAnswer) != 0 && !seen.decision) return std::nullopt;
	const auto& run = seen.run;
	CardSourceItem item;
	item.project = run.project;
	std::string summary, action;
	if (what & kAnswer) {
		const auto& decision = *seen.decision;
		const auto then = consequences(*seen.flow, *state, seen.action.get());
		item.source_kind = kDecisionCards;
		item.source_key = decision.id;
		summary = "「" + seen.work->title + "」の判断: " + decision.command;
		action = "止まっている理由: " + decision.reason + "。対象: " + target_text(*seen.work, decision) + "。期限: " + clock_text(decision.expires_at) + " (日本時間)。" + then.allow +
			then.deny + "答えるのは画面からだけです。";
		item.raised_at = decision.created_at;
		item.link = site.web_base + "/ana#decision=" + decision.id;
	} else {
		const bool late = (what & kLate) != 0;
		const auto reason = late ? Reason{"予定の時間を過ぎても進んでいません", "画面で経過を確かめ、必要なら取り消してください"} : reason_of(run);
		item.source_kind = kAttentionCards;
		item.source_key = run.id;
		item.card_kind = CardKind::human_action;
		summary = "「" + seen.work->title + "」: " + reason.why;
		action = "止まっている所: 「" + place_text(run, *state) + "」。" + reason.next + "。";
		item.raised_at = late ? run.step.entered_at + state->stalled_after_ms : run.updated_at;
		item.link = site.web_base + "/ana#run=" + run.id;
	}
	item.summary = shared::clip_text(summary, control_cards::kSummaryMaxChars);
	item.human_action = shared::clip_text(action, kActionLetters);
	return item;
}

void put(Json& out, const char* key, const std::string& value) {
	if (!value.empty()) out[key] = value;
}

//views.cpp の summary_of と同じ 1 行
std::string run_line(const RunSeen& seen, std::uint8_t what) {
	const auto& run = seen.run;
	const auto* state = seen.state();
	Json out = {{"id", run.id}, {"work", run.work}, {"title", seen.work ? seen.work->title : ""}, {"project", run.project}, {"flow", run.flow}, {"flowSummary", seen.flow ? seen.flow->summary : ""},
		{"status", std::string(name_of(run.status))}, {"statusText", std::string(status_text(run.status))}, {"state", run.state},
		{"stateText", state != nullptr ? place_text(run, *state) : ""}, {"stalled", (what & kLate) != 0}, {"unsure", run.step.lost_at.has_value()}, {"needsPerson", (what & kNeedsPerson) != 0},
		{"createdAt", format_time(run.created_at)}, {"updatedAt", format_time(run.updated_at)}};
	if (run.finished_at) out["finishedAt"] = format_time(*run.finished_at);
	const auto visits = run.visits.find(run.state);
	out["visits"] = visits == run.visits.end() ? 0 : visits->second;
	if (!is_terminal(run.status)) {
		out["enteredAt"] = format_time(run.step.entered_at);
		const auto reason = reason_of(run);
		put(out, "why", reason.why);
		put(out, "next", reason.next);
	}
	put(out, "reason", run.reason);
	put(out, "message", run.message);
	return lapilli::json::stringify(out);
}

std::string shown(const Json& value) { return value.is_string() ? value.get<std::string>() : value.dump(); }

Json request_rows(const Json& args) {
	Json out = Json::array();
	for (const auto& [name, value] : args.items()) {
		if (!value.is_object()) out.push_back({{"name", name}, {"value", shown(value)}});
		else for (const auto& [part, inner] : value.items()) out.push_back({{"name", name + "." + part}, {"value", shown(inner)}});
	}
	return out;
}

//views.cpp の decision_json と同じ 1 行。最後の canAnswer は見る人で変わるので、閉じずに置く
std::string question_line(const RunSeen& seen) {
	const auto& decision = *seen.decision;
	const auto& run = seen.run;
	Json out = {{"id", decision.id}, {"rev", decision.rev}, {"run", decision.run}, {"project", decision.project}, {"title", seen.work ? seen.work->title : ""},
		{"command", decision.command}, {"reason", decision.reason}, {"role", decision.role}, {"status", std::string(name_of(decision.status))}, {"attempt", decision.attempt},
		{"createdAt", format_time(decision.created_at)}, {"expiresAt", format_time(decision.expires_at)}};
	if (seen.work) out["target"] = target_text(*seen.work, decision);
	if (decision.choice) out["choice"] = std::string(name_of(*decision.choice));
	put(out, "settledBy", decision.settled_by);
	if (decision.settled_at) out["settledAt"] = format_time(*decision.settled_at);
	put(out, "taskRevision", decision.task_revision);
	put(out, "inputHash", decision.input_hash);
	put(out, "idem", decision.idem);
	if (decision.pin) out["pin"] = to_json(*decision.pin);
	if (const auto* state = seen.state()) {
		const auto then = consequences(*seen.flow, *state, seen.action.get());
		out["then"] = {{"allow", then.allow}, {"deny", then.deny}, {"expire", then.expire}, {"writes", then.writes}};
		Json asked = state->ask ? run.step.args : run.inputs;
		if (state->ask) {
			for (const auto& [name, binding] : state->with) {
				if (binding.source == Binding::Source::written) asked[name] = seen.flow->texts.at(binding.name);
			}
		}
		out["request"] = request_rows(asked);
	}
	auto line = lapilli::json::stringify(out);
	line.pop_back();
	return line;
}

template <class T>
void reach(std::vector<T>& column, std::size_t size) {
	if (column.size() < size) column.resize(size);
}
std::size_t size_for(const std::vector<Row>& rows) { return rows.empty() ? 0 : std::ranges::max(rows) + 1; }

std::string joined(std::string_view head, std::size_t size) {
	std::string out;
	out.reserve(size);
	out += head;
	return out;
}

} // namespace

void Runs::take(RunsChange&& change) {
	if (!change.rows.empty()) ++mark;
	const auto size = size_for(change.rows);
	reach(changed_at, size);
	reach(seen, size);
	if (late_at.size() < size) late_at.resize(size, kNever);
	for (std::size_t i = 0; i < change.rows.size(); ++i) {
		const auto row = change.rows[i];
		auto& one = seen[row] = std::move(change.seen[i]);
		const auto* state = one ? one->state() : nullptr;
		late_at[row] = state != nullptr && moving(one->run) ? one->run.step.entered_at + state->stalled_after_ms : kNever;
		changed_at[row] = mark;
	}
	if (!change.moved) return;
	order = std::move(change.order);
	questions = std::move(change.questions);
}

void Waits::take(WaitsChange&& change) {
	seen_runs = change.seen_runs;
	if (change.rows.empty()) return;
	++mark;
	const auto size = size_for(change.rows);
	reach(changed_at, size);
	reach(what, size);
	for (std::size_t i = 0; i < change.rows.size(); ++i) {
		what[change.rows[i]] = change.what[i];
		changed_at[change.rows[i]] = mark;
	}
}

void Items::take(ItemsChange&& change) {
	seen_waits = change.seen_waits;
	if (change.shown) ++mark;
	reach(wanted, size_for(change.rows));
	for (std::size_t i = 0; i < change.rows.size(); ++i) wanted[change.rows[i]] = std::move(change.items[i]);
}

void Lines::take(LinesChange&& change) {
	seen_waits = change.seen_waits;
	seen_runs = change.seen_runs;
	const auto size = size_for(change.rows);
	reach(text, size);
	if (!change.role.empty()) {
		reach(role, size);
		reach(project, size);
	}
	for (std::size_t i = 0; i < change.rows.size(); ++i) {
		const auto row = change.rows[i];
		text[row] = std::move(change.text[i]);
		if (change.role.empty()) continue;
		role[row] = std::move(change.role[i]);
		project[row] = std::move(change.project[i]);
	}
	if (change.order) order = std::move(*change.order);
}

WaitsChange judge(const Runs& runs, const Waits& own, const Time& time) {
	WaitsChange out;
	out.seen_runs = runs.mark;
	const auto count = static_cast<Row>(runs.late_at.size());
	const auto known = static_cast<Row>(own.what.size());
	//先に 1 列ずつ、変わった行と、遅れに入った行だけを拾う
	for (Row row = 0; row < count; ++row) {
		const bool late = time.now_ms > runs.late_at[row];
		const bool was = row < known && (own.what[row] & kLate) != 0;
		if (late == was && runs.changed_at[row] <= own.seen_runs) [[likely]] continue;
		std::uint8_t what = late ? kLate : 0;
		if (const auto& one = runs.seen[row]) {
			if (needs_attention(one->run, late)) what |= kNeedsPerson;
			if (one->run.status == RunStatus::waiting_person && one->decision) what |= kAnswer;
		}
		out.rows.push_back(row);
		out.what.push_back(what);
	}
	return out;
}

ItemsChange write_items(const Runs& runs, const Waits& waits, const Items& own, const Site& site) {
	ItemsChange out{newer(waits.changed_at, own.seen_waits), {}, false, waits.mark};
	for (const auto row : out.rows) {
		auto item = runs.seen[row] ? item_of(*runs.seen[row], waits.what[row], site) : std::nullopt;
		if (!same_item(item, row < own.wanted.size() ? own.wanted[row] : std::nullopt)) out.shown = true;
		out.items.push_back(std::move(item));
	}
	return out;
}

std::optional<Settled> due(const Items& own, const Time& time) {
	if (own.mark == own.settled.mark && time.now_ms - own.settled.at < kCardsEveryMs) return std::nullopt;
	return Settled{own.mark, time.now_ms};
}

Deeds settle(const Items& own, const Runs& runs, const KeptCards& kept, const Time& time) {
	Deeds out;
	out.at = time.now_ms;
	std::map<std::pair<std::string_view, std::string_view>, const Kept*> mine;
	for (const auto& card : kept.cards) mine.emplace(std::pair(std::string_view(card.source_kind), std::string_view(card.source_key)), &card);
	for (const std::string_view kind : {kDecisionCards, kAttentionCards}) {
		for (const auto row : runs.order) {
			if (row >= own.wanted.size() || !own.wanted[row] || own.wanted[row]->source_kind != kind) continue;
			const auto& item = *own.wanted[row];
			const auto at = mine.find({item.source_kind, item.source_key});
			if (at == mine.end()) {
				out.open.push_back(item);
				continue;
			}
			const auto& card = *at->second;
			if (card.open && (card.summary != item.summary || card.link != item.link || card.human_action != item.human_action || card.card_kind != item.card_kind || card.owner_user_id != item.owner_user_id)) {
				out.refresh.push_back({card.id, item});
			}
			mine.erase(at);
		}
	}
	for (const auto& card : kept.cards) {
		if (card.open && mine.contains({card.source_kind, card.source_key})) out.close.push_back(card.id);
	}
	return out;
}

Settled remember(const Settled& done) { return done; }

LinesChange write_run_lines(const Runs& runs, const Waits& waits, const Lines& own) {
	LinesChange out;
	out.rows = newer(waits.changed_at, own.seen_waits);
	out.seen_waits = waits.mark;
	out.seen_runs = runs.mark;
	for (const auto row : out.rows) out.text.push_back(runs.seen[row] ? run_line(*runs.seen[row], waits.what[row]) : std::string());
	if (runs.mark == own.seen_runs) return out;
	out.order = runs.order;
	std::ranges::sort(*out.order, std::ranges::greater{}, [&](Row row) { return runs.seen[row]->run.updated_at; });
	return out;
}

LinesChange write_question_lines(const Runs& runs, const Waits& waits, const Lines& own) {
	LinesChange out;
	out.rows = newer(waits.changed_at, own.seen_waits);
	out.seen_waits = waits.mark;
	out.seen_runs = runs.mark;
	for (const auto row : out.rows) {
		const bool asks = runs.seen[row] && runs.seen[row]->decision && (waits.what[row] & kAnswer) != 0;
		out.text.push_back(asks ? question_line(*runs.seen[row]) : std::string());
		out.role.push_back(asks ? runs.seen[row]->decision->role : std::string());
		out.project.push_back(asks ? runs.seen[row]->decision->project : std::string());
	}
	if (runs.mark != own.seen_runs) out.order = runs.questions;
	return out;
}

std::string join_runs(const Lines& open, const Runs& ended, const Lines& ended_lines) {
	std::size_t size = 16;
	for (const auto row : open.order) size += open.text[row].size() + 1;
	for (const auto row : ended.order) size += ended_lines.text[row].size() + 1;
	auto out = joined("{\"runs\":[", size);
	const auto add = [&out](const std::string& line) {
		if (out.back() != '[') out += ',';
		out += line;
	};
	for (const auto row : open.order) add(open.text[row]);
	for (const auto row : ended.order) add(ended_lines.text[row]);
	out += "]}";
	return out;
}

std::string join_questions(const Lines& own, const Asker& asker, const MayAnswer& may) {
	std::size_t size = 64;
	for (const auto row : own.order) size += own.text[row].size() + 24;
	auto out = joined("{\"decisions\":[", size);
	for (const auto row : own.order) {
		if (own.text[row].empty()) continue;	//もう答えを待っていない
		if (out.back() != '[') out += ',';
		out += own.text[row];
		out += asker.verified && may.row[row] != 0 ? ",\"canAnswer\":true}" : ",\"canAnswer\":false}";
	}
	out += asker.verified ? "],\"viewer\":{\"verified\":true}}" : "],\"viewer\":{\"verified\":false}}";
	return out;
}

} // namespace concordia::ana::surface::monad
