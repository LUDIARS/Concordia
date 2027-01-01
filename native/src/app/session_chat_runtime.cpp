// Domain: runtime-orchestration
#include "app/session_chat_runtime.hpp"

#include "shared/text.hpp"

#include <chrono>
#include <stdexcept>
#include <utility>

namespace concordia::app {

namespace {

constexpr std::chrono::milliseconds kTick{1000};

//機械の時計を直しても期限がずれない時計
std::int64_t steady_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

} // namespace

SessionChatRuntime::SessionChatRuntime(const config::Env& env, Log log) : enabled_(config::read_switch(env, "CONCORDIA_SESSION_CHAT")), assistant_(config::read_switch(env, "CONCORDIA_ASSISTANT_CHAT")), log_(std::move(log)) {}

void SessionChatRuntime::connect(http::RouteDeps& deps, federation::FederationRuntime* federation, bool sso) {
	if (!enabled_ && assistant_) throw std::runtime_error("CONCORDIA_ASSISTANT_CHAT=1 needs CONCORDIA_SESSION_CHAT=1");
	if (!enabled_) return;
	if (!federation) throw std::runtime_error("CONCORDIA_SESSION_CHAT=1 needs CONCORDIA_FEDERATION_LISTEN=1");
	if (deps.nexus.owners.empty()) throw std::runtime_error("CONCORDIA_SESSION_CHAT=1 needs CONCORDIA_NEXUS_OWNERS (which Cernere user owns which site)");
	nexus::SessionChatDeps relay_deps;
	relay_deps.send = [federation](const std::string& site_id, const federation::Frame& frame) { return federation->send(site_id, frame); };
	relay_deps.now_ms = steady_ms;
	relay_deps.new_id = shared::random_uuid;
	relay_deps.log = log_;
	if (assistant_) {
		passes_ = std::make_shared<interfaces::AssistantPasses>(steady_ms);
		relay_deps.opened = [passes = passes_](const std::string& site_id, const std::string& request_id, const std::optional<std::string>& run_id) { passes->settle(site_id, request_id, run_id); };
		relay_deps.closed = [passes = passes_](const std::string& site_id, const std::string& run_id) { passes->close(site_id, run_id); };
		deps.interfaces.passes = passes_.get();
		deps.session_chat.passes = passes_.get();
	}
	relay_ = std::make_shared<nexus::SessionChatRelay>(std::move(relay_deps), nexus::SessionChatLimits{});
	federation::ChatPort port;
	port.on_connected = [relay = relay_, passes = passes_](const std::string& site_id) {
		if (passes) passes->doubt_site(site_id);
		relay->site_connected(site_id);
	};
	port.on_frame = [relay = relay_](const std::string& site_id, const federation::Frame& frame) { relay->receive(site_id, frame); };
	port.on_disconnected = [relay = relay_](const std::string& site_id) { relay->site_disconnected(site_id); };
	federation->set_chat_port(std::move(port));

	auto& routes = deps.session_chat;
	routes.relay = relay_.get();
	routes.observations = deps.nexus.observations;
	routes.owners = deps.nexus.owners;
	routes.now_ms = deps.nexus.now_ms;
	if (deps.work.view.store) {
		routes.titles = [work = deps.work.view.store, now = deps.nexus.now_ms] {
			std::map<std::pair<std::string, std::string>, std::string> out;
			//新しい順に並ぶので、同じ走行ではいちばん新しい作業の題になる
			for (const auto& row : work->rows(now())) {
				if (row.item.run_id) out.try_emplace({row.site_id, *row.item.run_id}, row.item.title);
			}
			return out;
		};
	}
	if (deps.federation_sites.disconnect_site) {
		//失効した拠点の会話を残さない (観測・作業と同じ)
		deps.federation_sites.disconnect_site = [relay = relay_, passes = passes_, before = std::move(deps.federation_sites.disconnect_site)](const std::string& site_id) {
			before(site_id);
			relay->forget_site(site_id);
			if (passes) passes->forget_site(site_id);
		};
	}
	ticker_ = std::make_unique<shared::Periodic>("session chat", kTick, [relay = relay_] { relay->tick(); }, log_);
	log_(std::string("session chat on (/v1/chat/sessions") + (assistant_ ? " and /v1/chat/assistant" : "") + ", site owners only, kept in memory only" +
		(sso ? ")" : "; nobody can open it until CONCORDIA_WEB_PUBLIC_HOST enables the Cernere SSO)"));
}

void SessionChatRuntime::start() {
	if (ticker_) ticker_->start();
}
void SessionChatRuntime::stop() {
	if (ticker_) ticker_->stop();
}

} // namespace concordia::app
