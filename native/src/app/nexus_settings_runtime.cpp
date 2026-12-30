// Domain: runtime-orchestration
#include "app/nexus_settings_runtime.hpp"

#include <stdexcept>
#include <utility>

namespace concordia::app {

NexusSettingsRuntime::NexusSettingsRuntime(NexusSettingsRuntimeDeps deps) : deps_(std::move(deps)) {
	if (deps_.open_db) store_ = std::make_unique<nexus::SettingsStore>(deps_.open_db());
	else if (deps_.enabled) throw std::runtime_error("CONCORDIA_NEXUS_SETTINGS=1 needs CONCORDIA_DB_PATH");
}

void NexusSettingsRuntime::connect(http::RouteDeps& deps) {
	auto& routes = deps.nexus_settings;
	routes.sites = deps.nexus.sites;
	routes.enabled = deps_.enabled;
	routes.owners = deps.nexus.owners;
	if (!store_) return;
	approval_ = std::make_unique<nexus::SettingsApproval>(*store_,
		nexus::SettingsApprovalDeps{deps_.cards, deps.nexus.owners, deps.monitor.sites, deps.nexus.now_ms, deps.nexus.new_id});
	routes.approval = approval_.get();
	if (deps.federation_sites.disconnect_site) {
		//登録の消えた拠点の設定は、登録し直しても認め直しにする
		deps.federation_sites.disconnect_site = [this, before = std::move(deps.federation_sites.disconnect_site)](const std::string& site_id) {
			before(site_id);
			approval_->forget(site_id);
		};
	}
	if (!deps_.enabled) return;
	deps_.log(std::string("nexus settings approval on (POST /v1/nexus/settings; only the owner of a site can approve what loosens it") + (deps_.sso ? "" : "; nobody can approve without the Cernere SSO") +
		(deps.nexus.sites ? "" : "; receiving needs CONCORDIA_FEDERATION_LISTEN=1") + ")");
}

std::function<bool(const std::string&)> NexusSettingsRuntime::loop_approved() const {
	if (!deps_.enabled || !approval_) return {};
	return [approval = approval_.get()](const std::string& site_id) { return approval->loop_approved(site_id); };
}

} // namespace concordia::app
