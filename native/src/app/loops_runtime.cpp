// Domain: runtime-orchestration
// @spec ワークフローのループの見える化 / 4. 読み手
#include "app/loops_runtime.hpp"

#include "cron/policy.hpp"
#include "daily_goals/day.hpp"
#include "http/cron_job_routes.hpp"
#include "loops/definitions.hpp"
#include "loops/path_counts.hpp"

#include <chrono>
#include <stdexcept>
#include <utility>

namespace concordia::app {

namespace {

constexpr std::chrono::milliseconds kLedgerEvery{10'000};
constexpr std::chrono::milliseconds kReviewEvery{60'000};
constexpr std::int64_t kRereadMs = 60'000;	//書き込みが無くても読み直す間隔
constexpr std::int64_t kSweepMs = 24LL * 60 * 60 * 1000;

const loops::Workflow& workflow(std::string_view id) {
	const auto* found = loops::find_workflow(id);
	if (found == nullptr) throw std::logic_error("unknown workflow: " + std::string(id));
	return *found;
}

LoopsRuntimeDeps checked(LoopsRuntimeDeps deps) {
	if (!deps.open_db) throw std::runtime_error("CONCORDIA_LOOPS=1 needs CONCORDIA_DB_PATH");
	return deps;
}

} // namespace

LoopsRuntime::LoopsRuntime(LoopsRuntimeDeps deps)
	: deps_(checked(std::move(deps))), tables_(deps_.open_db(), {"data_version"}), gen5_(deps_.open_db()), steps_(deps_.open_db()), watcher_(steps_, deps_.now_ms, deps_.log),
	  ledgers_("loops ledgers", kLedgerEvery, [this] { if (!paused_.load()) look_at_ledgers(); }, deps_.log, true), reviews_("loops reviews", kReviewEvery, [this] { if (!paused_.load()) look_at_reviews(); }, deps_.log, true) {}

LoopsRuntime::Timing LoopsRuntime::timing() const {
	if (deps_.config == nullptr) {
		const daily_goals::Config defaults;
		return {defaults.boundary, defaults.checkpoint_minutes, cron::kDefaultLimitMinutes};
	}
	const auto stored = deps_.config->snapshot();
	const auto goals = daily_goals::read_config([&](const std::string& key) { return stored.get(settings::SettingStore::Meta, key); });
	return {goals.boundary, goals.checkpoint_minutes, http::cron_limit_minutes(stored)};
}

std::map<std::string, std::string> LoopsRuntime::site_names() const {
	std::map<std::string, std::string> out;
	if (!sites_) return out;
	for (const auto& site : sites_()) {
		if (site.name) out.emplace(site.site_id, *site.name);
	}
	return out;
}

bool LoopsRuntime::ledgers_moved(std::int64_t now_ms) {
	const auto version = tables_.read([](org::Tx& tx) {
		const auto row = tx.first("PRAGMA data_version");
		return row ? row->at("data_version").get<std::int64_t>() : 0;
	});
	if (version == version_ && now_ms - read_at_ < kRereadMs) return false;
	version_ = version;
	read_at_ = now_ms;
	return true;
}

void LoopsRuntime::read_ledgers() {
	const auto when = timing();
	const auto names = site_names();
	const auto items = [&](std::string_view id, auto&& read) {
		watcher_.refresh_items(workflow(id), [&](std::int64_t now) { return tables_.read([&](org::Tx& tx) { return read(tx, now); }); });
	};
	items(loops::id::kAutoLoop, [&](org::Tx& tx, std::int64_t now) {
		return loops::read_auto_loop(tx, [&](const std::string& site) { const auto name = names.find(site); return name == names.end() ? site : name->second; }, now);
	});
	items(loops::id::kSprint, [](org::Tx& tx, std::int64_t) { return loops::read_sprints(tx); });
	items(loops::id::kDailyGoal, [&](org::Tx& tx, std::int64_t now) { return loops::read_daily_goals(tx, when.boundary, when.checkpoint_minutes, now); });
	items(loops::id::kCronJob, [&](org::Tx& tx, std::int64_t now) { return loops::read_cron_jobs(tx, when.cron_limit_minutes, now); });
	items(loops::id::kTriage, [](org::Tx& tx, std::int64_t now) { return loops::read_triage(tx, now); });
	watcher_.refresh_items(workflow(loops::id::kGen5), [&](std::int64_t now) -> std::optional<loops::Items> {
		const bool used = tables_.read([](org::Tx& tx) { return tx.has_table("management_events") && tx.has_table("merge_playtest_returns"); });
		return used ? std::optional(loops::read_gen5(gen5_, now)) : std::nullopt;
	});
	for (const auto& path : loops::workflows()) {
		if (path.loops) continue;
		watcher_.refresh_counts(path, [&](std::int64_t now) { return tables_.read([&](org::Tx& tx) { return loops::count_path(tx, path.id, now); }); });
	}
}

void LoopsRuntime::look_at_ledgers() {
	const auto now = deps_.now_ms();
	if (ledgers_moved(now)) read_ledgers();
	//運営エンジンの台帳は別のファイルなので、DB の版では変わり目が分からない
	watcher_.refresh_items(workflow(loops::id::kAna), [&](std::int64_t) { return ana_runs_ ? std::optional(loops::ana_items(ana_runs_())) : std::nullopt; });
	if (now - swept_at_ >= kSweepMs) {
		steps_.sweep(now);
		swept_at_ = now;
	}
}

void LoopsRuntime::look_at_reviews() {
	watcher_.refresh_items(workflow(loops::id::kReview), [&](std::int64_t) { return deps_.reviews ? std::optional(loops::review_items(deps_.reviews())) : std::nullopt; });
}

loops::RunHistory LoopsRuntime::history(const loops::Workflow& of, const loops::Item& item) {
	loops::RunHistory out;
	out.steps = steps_.history(of.id, item.key);
	if (!item.past.empty()) {
		out.laps = item.past;
	} else if (!item.family.empty()) {
		out.laps = steps_.family_laps(of.id, item.family);
	} else if (of.id == loops::id::kGen5) {
		//周の始まりは元の台帳に残っているので、この表を足す前の周も出せる
		const auto aliases = gen5::event_project_aliases(item.key, gen5_.event_project_codes(), gen5_.list());
		out.laps = tables_.read([&](org::Tx& tx) { return loops::gen5_laps(tx, aliases); });
	} else {
		out.laps = loops::past_laps(out.steps);
	}
	return out;
}

void LoopsRuntime::connect(http::RouteDeps& deps) {
	sites_ = deps.monitor.sites;
	deps.loops.snapshot = [this] { return watcher_.snapshot(); };
	deps.loops.history = [this](const loops::Workflow& of, const loops::Item& item) { return history(of, item); };
	deps.loops.owners = deps.nexus.owners;
	deps.loops.now_ms = deps_.now_ms;
	deps.loops.control = [this](const std::string& action) { return control(action); };
	deps_.log("workflow loops on (/loops, /v1/loops; read only)");
}

lapilli::json::Json LoopsRuntime::control(const std::string& action) {
	if (action == "pause") {
		paused_.store(true);
	} else if (action == "resume" || action == "advance") {
		if (action == "resume") paused_.store(false);
		look_at_ledgers();
		look_at_reviews();
		last_advance_at_.store(deps_.now_ms());
	} else if (action != "state") {
		throw std::invalid_argument("unknown loops control action: " + action);
	}
	return lapilli::json::Json{{"paused", paused_.load()}, {"lastAdvanceAt", last_advance_at_.load()}};
}

void LoopsRuntime::start() {
	ledgers_.start();
	reviews_.start();
}

void LoopsRuntime::stop() {
	ledgers_.stop();
	reviews_.stop();
}

} // namespace concordia::app
