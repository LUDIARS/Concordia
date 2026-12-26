// Domain: runtime-orchestration
#include "app/director_runtime.hpp"

#include "admin/admin_settings.hpp"
#include "shared/iso_time.hpp"
#include "teams/surfaces.hpp"

namespace concordia::app {

using lapilli::json::Json;

namespace {

constexpr std::string_view kLedgerPrefix = "federation:";	//残りの仕事の一覧が台帳のタスクに付ける接頭辞

lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
	director::ensure_schema(db);
	return db;
}

const char* status_name(federation::AssignmentState state) {
	switch (state) {
	case federation::AssignmentState::Queued: return "queued";
	case federation::AssignmentState::Leased: return "running";
	case federation::AssignmentState::Done: return "completed";
	case federation::AssignmentState::NeedsHuman: return "blocked";
	case federation::AssignmentState::Failed:
	case federation::AssignmentState::Rejected: return "failed";
	}
	return "failed";
}

} // namespace

DirectorRuntime::DirectorRuntime(DirectorRuntimeDeps deps)
	: deps_(std::move(deps)), store_(prepared(deps_.open_db()), director::integer_columns()), service_(store_, deps_.clock, [this](const std::string& case_id) {
		  if (!deps_.enabled || !deps_.guild) return;
		  if (!lane_.post([this, case_id] { update_card(case_id); })) deps_.log("director: status card dropped (busy)");
	  }) {}

void DirectorRuntime::start() {
	if (!deps_.enabled || tick_) return;
	using namespace std::chrono_literals;
	tick_ = std::make_unique<shared::Periodic>("director-patrol", 30min, 15s, [this] { patrol(); }, deps_.log);
	tick_->start();
}

void DirectorRuntime::stop() {
	if (tick_) tick_->stop();
	lane_.stop();
}

bool DirectorRuntime::workflow_on() const {
	if (!deps_.config || !deps_.env) return true;
	return admin::AdminSettings(deps_.config->snapshot(), *deps_.env).workflow("director").enabled;
}

void DirectorRuntime::patrol() {
	if (!deps_.enabled || !workflow_on()) return;
	for (auto& [key, entry] : escalated_) {
		if (!entry.unsent.empty() && deps_.notify(entry.unsent)) entry.unsent.clear();
	}
	for (const auto& team : store_.read([](org::Tx& tx) { return director::teams_with_cases(tx); })) {
		try {
			patrol_team(team);
		} catch (const std::exception& error) {
			deps_.log(std::string("director: patrol team failed: ") + error.what());	//1 チームの失敗でほかを止めない
		}
	}
}

std::optional<std::string> DirectorRuntime::run_status(const std::string& run_id) {
	const bool prefixed = run_id.starts_with(kLedgerPrefix);
	const auto id = prefixed ? run_id.substr(kLedgerPrefix.size()) : run_id;
	if (deps_.ledger_task) {
		if (const auto task = deps_.ledger_task(id)) return status_name(task->state);
	}
	const auto stored = store_.read([&](org::Tx& tx) -> std::optional<std::string> {
		if (!tx.has_table("delegation_runs")) return std::nullopt;
		const auto row = tx.first("SELECT status FROM delegation_runs WHERE id = ?", {id});
		return row ? org::text_of(*row, "status") : std::nullopt;
	});
	if (stored) return stored;
	//台帳はメモリにだけあり、再起動で消える。消えたタスクを失敗とみなして工程を止めない (人か作業者の更新を待つ)
	if (prefixed || id.starts_with("task-")) return "running";
	return std::nullopt;
}

void DirectorRuntime::patrol_team(const std::string& team_id) {
	const auto views = store_.read([&](org::Tx& tx) {
		std::vector<director::CaseView> out;
		for (auto& row : director::list_cases(tx, team_id, 200)) {
			auto steps = director::list_steps(tx, row.at("id").get<std::string>());
			out.push_back({std::move(row), std::move(steps)});
		}
		return out;
	});
	std::set<std::string> stale;	//見ている間にほかで変わった案件
	const auto view_of = [&](const std::string& id) { return std::find_if(views.begin(), views.end(), [&](const auto& view) { return view.row.at("id") == Json(id); }); };
	for (const auto& action : director::plan_patrol(views, [this](const std::string& id) { return run_status(id); })) {
		const auto case_id = action.at("caseId").get<std::string>();
		const auto type = action.at("type").get<std::string>();
		if (stale.contains(case_id) || type == "launch") continue;	//C++ 版は工程を起動しない
		if (type == "escalate") {
			if (const auto view = view_of(case_id); view != views.end()) escalate(*view, action.at("reason").get<std::string>(), action.at("detail").get<std::string>());
			continue;
		}
		const bool done = type == "advance";
		if (!service_.settle(action.at("stepId").get<std::string>(), done ? "completed" : "blocked", done ? std::nullopt : std::optional(action.at("note").get<std::string>()))) stale.insert(case_id);
	}
	for (const auto& view : views) {
		const auto id = view.row.at("id").get<std::string>();
		if (stale.contains(id)) continue;
		const auto stall = store_.write([&](org::Tx& tx) {
			const auto before = director::stall_ticks(tx, id);
			const auto verdict = director::judge_stall(view.steps, before);
			if (verdict.ticks != before) director::set_stall_ticks(tx, id, verdict.ticks);
			return verdict;
		});
		if (stall.stalled) escalate(view, "stalled", "case「" + view.row.at("title").get<std::string>() + "」に実行可能な step が無い状態が " + std::to_string(stall.ticks) + " tick 続いています。");
	}
}

void DirectorRuntime::escalate(const director::CaseView& view, const std::string& reason, const std::string& detail) {
	const auto day = shared::format_iso_ms(deps_.clock.now_ms()).substr(0, 10);
	const auto id = view.row.at("id").get<std::string>();
	std::erase_if(escalated_, [&](const auto& entry) { return entry.second.day != day && entry.second.unsent.empty(); });
	if (escalated_.contains(id + ":" + reason)) return;
	auto text = "**Director 巡回: 判断が必要 — " + view.row.at("title").get<std::string>() + "**\n" + detail + "\n\n(理由: " + reason + " / case: " + id + ")";
	if (!deps_.notify || deps_.notify(text)) text.clear();
	escalated_.emplace(id + ":" + reason, Escalation{day, std::move(text)});
}

void DirectorRuntime::update_card(const std::string& case_id) {
	if (!deps_.guild) return;
	try {
		struct Found {
			director::CaseView view;
			std::optional<std::string> channel;
			std::optional<std::string> message;
			bool ours = false;	//子会社でないチーム
		};
		const auto found = store_.read([&](org::Tx& tx) -> std::optional<Found> {
			auto row = director::find_case(tx, case_id);
			if (!row || !row->at("team_id").is_string()) return std::nullopt;
			const auto card = tx.first("SELECT status_card_channel_id, status_card_message_id FROM director_cases WHERE id = ?", {case_id});
			const auto team = tx.has_table("teams") ? tx.first("SELECT subsidiary_id FROM teams WHERE id = ?", {row->at("team_id")}) : std::nullopt;
			Found out;
			out.channel = org::text_of(*card, "status_card_channel_id");
			out.message = org::text_of(*card, "status_card_message_id");
			out.ours = team && !org::text_of(*team, "subsidiary_id");
			out.view = {std::move(*row), director::list_steps(tx, case_id)};
			return out;
		});
		if (!found || !found->ours) return;
		const auto channel = teams::surface_channel(store_, found->view.row.at("team_id").get<std::string>(), teams::kGoalSurface);
		if (!channel) return;
		const Json message{{"content", director::status_card(found->view.row, found->view.steps)}, {"allowed_mentions", Json{{"parse", Json::array()}}}};
		const auto remember = [&](const std::optional<std::string>& channel_id, const std::optional<std::string>& message_id) {
			store_.write([&](org::Tx& tx) {
				return tx.exec("UPDATE director_cases SET status_card_channel_id = ?, status_card_message_id = ? WHERE id = ?", {org::or_null(channel_id), org::or_null(message_id), case_id});
			});
		};
		if (found->message && found->channel == channel) {
			try {
				deps_.guild->edit(*channel, *found->message, message);
				return;
			} catch (const teams::DiscordError& error) {
				if (error.status != 404) throw;	//消されたときだけ出し直す。届かなかっただけなら次の変化で書き直す
			}
		}
		if (found->message) remember(std::nullopt, std::nullopt);
		remember(channel, deps_.guild->send(*channel, message).at("id").get<std::string>());
	} catch (const std::exception& error) {
		deps_.log(std::string("director: status card failed: ") + error.what());
	}
}

} // namespace concordia::app
