// Domain: runtime-orchestration
// @spec 出来事の一覧 / 4. 台帳
#include "app/event_feed_runtime.hpp"

#include "app/nexus_inbound.hpp"
#include "service_status/projection.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace concordia::app {

using event_feed::Origin;

namespace {

constexpr std::chrono::milliseconds kNearEvery{10'000};
constexpr std::chrono::milliseconds kFarEvery{60'000};
constexpr std::int64_t kRereadMs = 60'000;
constexpr std::int64_t kSweepMs = 60LL * 60 * 1000;
constexpr std::int64_t kSilentMs = 120'000;	//Hub の読み取りが 1 回落ちただけの物は、届かないと言わない

EventFeedRuntimeDeps checked(EventFeedRuntimeDeps deps) {
	if (!deps.open_db) throw std::runtime_error("CONCORDIA_EVENT_FEED=1 needs CONCORDIA_DB_PATH");
	return deps;
}

} // namespace

std::optional<event_feed::Ledger::Options> read_event_feed_options(const config::Env& env, bool db_available) {
	if (!config::read_switch_default_on(env, "CONCORDIA_EVENT_FEED")) return std::nullopt;
	if (!db_available) {
		if (env.get("CONCORDIA_EVENT_FEED") == "1") throw std::runtime_error("CONCORDIA_EVENT_FEED=1 needs CONCORDIA_DB_PATH");
		return std::nullopt;
	}
	event_feed::Ledger::Options out;
	out.keep_days = read_days(env, "CONCORDIA_EVENT_FEED_RETENTION_DAYS", out.keep_days);
	out.hook_keep_days = read_nexus_inbound_options(env).hook_log_days;
	return out;
}

EventFeedRuntime::EventFeedRuntime(EventFeedRuntimeDeps deps)
	: deps_(checked(std::move(deps))), ledger_(deps_.open_db(), deps_.options, deps_.now_ms()), near_("event feed", kNearEvery, [this] { look_near(); }, deps_.log, true),
	  far_("event feed far", kFarEvery, [this] { look_far(); }, deps_.log, true) {}

//元の 1 つが読めなくても、ほかは進める
void EventFeedRuntime::attempt(Origin origin, const std::function<void()>& run) {
	try {
		run();
		const std::lock_guard lock(mutex_);
		failing_.erase(origin);
	} catch (const std::exception& error) {
		const std::lock_guard lock(mutex_);
		if (failing_.insert(origin).second) deps_.log("event feed: " + std::string(event_feed::rule_of(origin).name) + " を読めません: " + error.what());
	}
}

void EventFeedRuntime::look_at_hub(std::int64_t now_ms) {
	if (board_ == nullptr) return;
	std::set<std::string> covered;
	{
		const std::lock_guard lock(mutex_);
		covered = covered_;
	}
	std::vector<event_feed::ServiceSight> sights;
	for (const auto& seen : board_->sights(now_ms)) {
		event_feed::ServiceSight sight{.site = {}, .code = seen.code, .name = seen.name, .up = std::nullopt, .at = now_ms, .quiet = covered.contains(seen.code)};
		if (hub::is_current(seen.state)) {
			silent_.erase(seen.code);
			sight.up = true;
		} else if (seen.state == hub::DisplayState::unreachable) {
			sight.at = silent_.try_emplace(seen.code, now_ms).first->second;
			if (now_ms - sight.at >= kSilentMs) sight.up = false;
		}
		sights.push_back(std::move(sight));
	}
	ledger_.observe_services(Origin::hub, sights, now_ms);
}

void EventFeedRuntime::look_at_services(std::int64_t now_ms) {
	std::set<std::string> covered;
	std::vector<event_feed::ServiceSight> sights;
	const auto snapshot = services_();
	//古い観測を「分からない」に直す所は、稼働の表と同じ物を使う
	const auto seen = service_status::project_status(snapshot, std::nullopt, static_cast<double>(now_ms));
	for (const auto& service : seen.services) {
		const bool known = service.state == service_status::Health::up || service.state == service_status::Health::down;
		const auto site = std::ranges::find(seen.sites, service.site_id, &service_status::StatusSite::id);
		if (known && site != seen.sites.end() && site->self) covered.insert(service.code);
		sights.push_back({.site = service.site_id, .code = service.code, .name = service.name, .up = known ? std::optional(service.state == service_status::Health::up) : std::nullopt,
			.at = service.checked_at ? static_cast<std::int64_t>(*service.checked_at) : now_ms});
	}
	ledger_.observe_services(Origin::excubitor, sights, now_ms);
	const std::lock_guard lock(mutex_);
	covered_ = std::move(covered);
}

void EventFeedRuntime::look_near() {
	const auto now = deps_.now_ms();
	//ほかの接続の書き込みが無くても、1 分に 1 度は読む (続きの残っている物と、前に読めなかった物のため)
	if (ledger_.moved() || now - read_at_ >= kRereadMs) {
		read_at_ = now;
		for (const auto& follower : event_feed::Ledger::followers()) {
			if (deps_.followed.contains(follower.origin)) attempt(follower.origin, [&] { ledger_.follow(follower, now); });
		}
	}
	attempt(Origin::hub, [&] { look_at_hub(now); });
	if (now - swept_at_ >= kSweepMs) {
		ledger_.sweep(now);
		swept_at_ = now;
	}
}

void EventFeedRuntime::look_far() {
	if (services_) {
		attempt(Origin::excubitor, [&] {
			try {
				look_at_services(deps_.now_ms());
			} catch (const std::exception&) {
				//Excubitor が黙ったら、Hub の見た様子を使う
				const std::lock_guard lock(mutex_);
				covered_.clear();
				throw;
			}
		});
	}
	if (deps_.reviews) attempt(Origin::revisor, [&] { ledger_.observe_reviews(deps_.reviews(), deps_.now_ms()); });
}

void EventFeedRuntime::connect(http::RouteDeps& deps) {
	auto& out = deps.event_feed;
	out.ledger = &ledger_;
	out.running = deps_.followed;
	out.owners = deps.nexus.owners;
	out.keep_days = deps_.options.keep_days;
	out.now_ms = deps_.now_ms;
	if (deps.nexus.sites != nullptr) {
		out.running.insert(Origin::nexus);
		deps.nexus.observed = [this](const std::string& site, const nexus::ObservationReport& report, const std::vector<std::string>& ignored) {
			attempt(Origin::nexus, [&] { ledger_.observe_sessions(site, report, ignored, deps_.now_ms()); });
		};
		if (deps.federation_sites.disconnect_site) {
			deps.federation_sites.disconnect_site = [this, before = std::move(deps.federation_sites.disconnect_site)](const std::string& site) {
				before(site);
				ledger_.forget_site(site);
			};
		}
	}
	if (deps.board != nullptr && deps.hub_services > 0) {
		board_ = deps.board;
		out.running.insert(Origin::hub);
	}
	if (deps.service_status.read) {
		services_ = deps.service_status.read;
		out.running.insert(Origin::excubitor);
	}
	if (deps_.reviews) out.running.insert(Origin::revisor);
	out.loops = deps.loops.snapshot;
	out.failing = [this] {
		const std::lock_guard lock(mutex_);
		return failing_;
	};
	deps_.log("event feed on (GET /v1/event-feed, kept " + std::to_string(deps_.options.keep_days) + " days; read only)");
}

void EventFeedRuntime::start() {
	near_.start();
	far_.start();
}

void EventFeedRuntime::stop() {
	near_.stop();
	far_.stop();
}

} // namespace concordia::app
