// Domain: runtime-orchestration
#include "app/auto_loop_runtime.hpp"

#include <chrono>
#include <stdexcept>
#include <utility>

namespace concordia::app {

namespace {

constexpr std::chrono::milliseconds kReportEvery{30'000};
constexpr const char* kReportChannelKey = "houkoku_channel_id";

} // namespace

AutoLoopRuntime::AutoLoopRuntime(AutoLoopRuntimeDeps deps) : deps_(std::move(deps)) {
	if (!deps_.open_db) {
		if (deps_.enabled) throw std::runtime_error("CONCORDIA_NEXUS_LOOP=1 needs CONCORDIA_DB_PATH");
		return;
	}
	if (deps_.enabled && !deps_.settings_approved) throw std::runtime_error("CONCORDIA_NEXUS_LOOP=1 needs CONCORDIA_NEXUS_SETTINGS=1 (the owner approves the loop there)");
	store_ = std::make_unique<auto_loop::Store>(deps_.open_db(), deps_.clock);
	sweeper_ = std::make_unique<shared::Periodic>("auto loop sweep", std::chrono::hours(1), [this] { store_->sweep(); }, deps_.log, true);
	if (!deps_.enabled || !deps_.discord || !deps_.config) return;
	auto_loop::Reporter::Deps reporter;
	reporter.rest = deps_.discord;
	reporter.channel_id = [config = deps_.config] { return config->snapshot().get(settings::SettingStore::Discord, kReportChannelKey); };
	reporter.log = deps_.log;
	reporter_ = std::make_unique<auto_loop::Reporter>(*store_, std::move(reporter));
	reports_ = std::make_unique<shared::Periodic>("auto loop reports", kReportEvery, [this] { reporter_->deliver(); }, deps_.log, true);
}

void AutoLoopRuntime::connect(http::RouteDeps& deps) {
	auto& routes = deps.auto_loop;
	routes.sites = deps.nexus.sites;
	routes.answers = deps.nexus.answers;
	routes.settings_approved = deps_.settings_approved;
	routes.view.store = store_.get();
	routes.view.enabled = deps_.enabled;
	routes.view.owners = deps.nexus.owners;
	routes.view.sites = deps.monitor.sites;
	routes.view.now_ms = deps_.clock.now_ms;
	routes.view.projects = [projects = deps_.projects] {
		std::vector<auto_loop::ProjectName> out;
		if (!projects) return out;
		for (const auto& row : projects->list()) out.push_back({row.code, row.project});
		return out;
	};
	if (deps_.enabled) {
		deps_.log(std::string("nexus loop state on (POST /v1/nexus/loop, /claims, /results; each Nexus runs its own loop and owns the switches") +
			(deps.nexus.sites ? "" : "; receiving needs CONCORDIA_FEDERATION_LISTEN=1") + ")");
	}
	if (store_ && deps.federation_sites.disconnect_site) {
		//失効した拠点が持っていた作業は、終わったか分からない。人が空けるまで、ほかの拠点に渡さない
		deps.federation_sites.disconnect_site = [this, before = std::move(deps.federation_sites.disconnect_site)](const std::string& site_id) {
			before(site_id);
			store_->forget(site_id);
		};
	}
}

void AutoLoopRuntime::start() {
	if (sweeper_) sweeper_->start();
	if (reports_) reports_->start();
}

void AutoLoopRuntime::stop() {
	if (reports_) reports_->stop();
	if (sweeper_) sweeper_->stop();
}

} // namespace concordia::app
