#include "app/management_runtime.hpp"

#include "management/event_log.hpp"
#include "notify/discord_config.hpp"
#include "org/registry.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/http/client.hpp>

namespace concordia::app {

using lapilli::json::Json;

namespace {

constexpr std::chrono::milliseconds kDispatchEvery{2000};
constexpr std::chrono::milliseconds kDeliverEvery{3000};
constexpr const char* kWaitingSource = "management-waiting-human";
constexpr const char* kChannelKey = "management_channel_id";

Json fetch_keys(const std::string& url) {
	lapilli::http::ClientRequest request;
	request.url = url;
	request.headers.emplace_back("accept", "application/json");
	request.connect_timeout = std::chrono::milliseconds(5000);
	request.timeout = std::chrono::milliseconds(5000);
	request.max_body = 1u << 20;
	const auto response = lapilli::http::fetch(request);
	if (!response.ok()) throw std::runtime_error("JWKS fetch failed");
	return lapilli::json::parse(response.body);
}

//名乗っている物だけ。持ち主のある拠点の走行は個人の物なので dots に見せない
Json live_sessions(nexus::ObservationStore& store, const std::map<std::string, std::string>& owners, const std::vector<std::string>& projects) {
	Json out = Json::array();
	for (const auto& session : nexus::visible_sessions(store, owners, hub::Viewer{}, shared::now_ms())) {
		const auto& project = session.observation.project_key;
		if (session.monitor_status() != "active" || !project || std::find(projects.begin(), projects.end(), *project) == projects.end()) continue;
		out.push_back(Json{{"id", session.observation.native_session_id}, {"project", *project}, {"branch", nullptr}, {"current_task", nullptr}});
	}
	return out;
}

} // namespace

ManagementRuntime::ManagementRuntime(ManagementRuntimeDeps deps, std::optional<ManagementDiscordDeps> discord) : deps_(std::move(deps)) {
	(void)management::EventLog(deps_.open_db());	//変更列の表を整える
	auto db = deps_.open_db();
	management::ensure_schema(db);
	management::ServicePorts ports;
	ports.now = shared::now_ms;
	ports.new_id = shared::random_uuid;
	ports.new_token = management::new_token;
	if (deps_.observations) {
		ports.live_sessions = [store = deps_.observations, owners = deps_.site_owners](const std::vector<std::string>& projects) { return live_sessions(*store, owners, projects); };
	}
	if (deps_.org_store) ports.department_exists = [store = deps_.org_store](const std::string& id) { return org::find_department(*store, id).has_value(); };
	service_ = std::make_unique<management::Service>(std::move(db), std::move(ports));
	if (!deps_.enabled) return;
	make_dispatcher(discord);
	if (discord) make_discord(*discord);
}

ManagementRuntime::~ManagementRuntime() { stop(); }

void ManagementRuntime::make_dispatcher(const std::optional<ManagementDiscordDeps>& discord) {
	management::DispatcherPorts ports;
	if (auto* ledger = deps_.ledger) {
		ports.submit = [ledger](const federation::SubmitTaskInput& input) { return ledger->submit(input).task_id; };
		ports.get = [ledger](const std::string& id) { return ledger->get(id); };
	}
	if (discord) {
		ports.post_alert = [rest = discord->rest, channel = discord->control_channel_id](const std::string& text) { return rest->send_message(channel, text).ok; };
	}
	ports.log = deps_.log;
	dispatcher_ = std::make_unique<management::Dispatcher>(*service_, std::move(ports));
	dispatch_tick_ = std::make_unique<shared::Periodic>("management dispatch", kDispatchEvery, [this] {
		dispatcher_->tick();
		sync_control_cards();
	}, deps_.log, true);
}

void ManagementRuntime::make_discord(const ManagementDiscordDeps& discord) {
	auto config_db = deps_.open_db();
	notify::ensure_discord_config_schema(config_db);
	const auto config = std::make_shared<notify::DiscordConfigRepository>(std::move(config_db));
	management::DiscordCardsDeps deps;
	deps.service = service_.get();
	deps.guild.emplace(discord.rest, discord.guild_id);
	deps.saved_channel = [config] { return config->get(kChannelKey); };
	deps.save_channel = [config](const std::string& id) { config->set(kChannelKey, id); };
	deps.allowed = discord.allowed;
	deps.responder = notify::rest_component_responder(*discord.rest);
	deps.log = deps_.log;
	cards_ = std::make_unique<management::DiscordCards>(std::move(deps));
	card_tick_ = std::make_unique<shared::Periodic>("management cards", kDeliverEvery, [this] { cards_->deliver(); }, deps_.log, true);
}

//人の判断待ちの依頼を管制カードにも出す
void ManagementRuntime::sync_control_cards() {
	if (!deps_.cards) return;
	std::vector<control_cards::CardSourceItem> items;
	for (const auto& request : service_->waiting_human()) {
		control_cards::CardSourceItem item;
		item.source_kind = kWaitingSource;
		item.source_key = "management:" + request.at("id").get<std::string>();
		item.card_kind = control_cards::CardKind::human_judgment;
		item.summary = "CDGD " + request.at("kind").get<std::string>() + " の人間判断待ち: " + request.at("purpose").get<std::string>();
		item.raised_at = request.at("updated_at").get<std::int64_t>();
		item.project = request.at("project_code").get<std::string>();
		item.link = deps_.web_url("/management");
		items.push_back(std::move(item));
	}
	control_cards::sync_source_cards(*deps_.cards, kWaitingSource, items, shared::random_uuid, shared::now_ms());
}

//設定の誤りやポートの取り合いで Cc 本体は止めない (CC-MGMT-07)
void ManagementRuntime::start_remote() {
	try {
		const auto config = http::read_management_remote(deps_.env, http::local_ipv4_addresses);
		if (!config) return;
		if (config->public_host && !config->access) deps_.log("dots entry: Cloudflare Access is not configured, every request for the public host is refused");
		remote_app_ = std::make_unique<http::ManagementRemoteApp>(*service_, *config, fetch_keys, shared::now_ms);
		lapilli::http::ServerOptions options;
		options.host = config->host;
		options.port = config->port;
		options.threads = 2;
		auto handler = lapilli::http::synchronous([app = remote_app_.get()](const lapilli::http::ServerRequest& request) { return app->handle(request); });
		auto server = std::make_unique<lapilli::http::Server>(options, std::move(handler));
		const auto port = server->listen();
		server->start();
		remote_ = std::move(server);
		deps_.log("dots entry listening on " + config->host + ":" + std::to_string(port));
	} catch (const std::exception& error) {
		deps_.log(std::string("dots entry could not start: ") + error.what());
	}
}

std::string ManagementRuntime::describe() const {
	return std::string("management on (requests go to ") + (deps_.ledger ? "the federation task ledger" : "nowhere: no task ledger, they stay queued") + (cards_ ? "; cards in Discord" : "") + ")";
}

void ManagementRuntime::start() {
	if (!deps_.enabled) return;
	start_remote();
	if (dispatch_tick_) dispatch_tick_->start();
	if (card_tick_) card_tick_->start();
}

void ManagementRuntime::stop() {
	if (remote_) {
		remote_->stop();
		remote_->wait();
		remote_.reset();
	}
	if (dispatch_tick_) dispatch_tick_->stop();
	if (card_tick_) card_tick_->stop();
}

} // namespace concordia::app
