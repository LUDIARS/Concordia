// concordia-glab-unity-hub: GLab の Unity 開発から使う Hub の入口 (TS 版 src/glab-unity-hub-worker.ts、計画の決定 67)。
// Concordia 本体とは別のプロセスで動き、同じ concordia.config.json・環境変数・Discord の設定を読む。足りなければ理由を出して終わる。
#include "actio/runtime.hpp"
#include "notify/discord_gateway.hpp"
#include "settings/bot_config.hpp"
#include "settings/config_tables.hpp"
#include "shared/iso_time.hpp"
#include "shared/secret_box.hpp"
#include "shared/text.hpp"
#include "unity_hub/runtime.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <thread>

using namespace concordia;

namespace {

std::atomic<bool> g_stop{false};
extern "C" void on_signal(int) { g_stop = true; }

void warn(const std::string& message) { std::cerr << "concordia-glab-unity-hub: " << message << "\n"; }

//画面で保存した値を先に、無ければ環境変数 (計画の決定 53)
std::optional<std::string> discord_token(const config::Env& env, const std::filesystem::path& directory) {
	constexpr const char* kName = "CONCORDIA_DISCORD_TOKEN";
	const auto db_path = env.get("CONCORDIA_DB_PATH");
	if (!db_path) return env.get(kName);
	lapilli::sqlite::OpenOptions options;
	options.wal = true;
	std::optional<shared::SecretBox> box;
	if (auto key = shared::resolve_secret_key(env.get("CONCORDIA_SECRET_KEY"), (directory / "concordia.secret.key").string())) box.emplace(std::move(*key));
	settings::ConfigTables tables(lapilli::sqlite::Database::open(*db_path, options), std::move(box));
	const auto stored = tables.snapshot();
	return settings::discord_env_with_db(stored, env, kName);
}

int run() {
	const config::ProcessEnv env;
	const auto directory = std::filesystem::current_path();
	unity_hub::RuntimeDeps deps;
	deps.config = unity_hub::load_config(env, directory);
	if (!deps.config.guild_id) throw std::runtime_error("GLAB_UNITY_HUB_GUILD_ID (or glabUnityHub.guildId) is not set");
	if (!deps.config.port) throw std::runtime_error("GLAB_UNITY_HUB_PORT is not set");
	const auto token = discord_token(env, directory);
	if (!token) throw std::runtime_error("Discord Bot token is not configured (Concordia Discord settings)");

	const auto raw_env = [](const std::string& name) -> std::optional<std::string> {
		const char* value = std::getenv(name.c_str());
		return value ? std::optional<std::string>(value) : std::nullopt;
	};
	const excubitor::ExcubitorClient catalog(excubitor::excubitor_base_url([&env](const char* name) { return env.get(name); }));
	actio::RuntimeOptions actio_options;
	actio_options.env = [raw_env](const char* name) { return raw_env(name); };
	actio_options.excubitor = &catalog;
	actio_options.log = warn;
	actio_options.warn = warn;
	actio::Runtime actio(std::move(actio_options));

	deps.store = unity_hub::HubStore::open(deps.config.db_path, true, shared::now_ms, warn);
	deps.discord = std::make_shared<const notify::DiscordRest>(notify::DiscordRestConfig{std::string(notify::kDiscordApiBase), *token});
	deps.find_service = [&catalog](const std::string& code) { return catalog.find_service(code, 5000); };
	deps.fetch = lapilli::http::fetch;
	deps.gh = pr::gh_cli_runner();
	deps.actio = actio.request();
	deps.binding_of = [projects = deps.config.projects, bindings = actio.bindings().configured()](const std::string& code) -> std::optional<actio::Binding> {
		const auto project = std::find_if(projects.begin(), projects.end(), [&](const auto& row) { return row.code == code; });
		const auto& name = project == projects.end() ? code : project->actio_project;
		const auto binding = std::find_if(bindings.begin(), bindings.end(), [&](const auto& row) { return row.project == name; });
		return binding == bindings.end() ? std::nullopt : std::optional(*binding);
	};
	deps.env = raw_env;
	deps.now_ms = shared::now_ms;
	deps.new_uuid = shared::random_uuid;
	deps.warn = warn;
	const auto policy = std::string(unity_hub::name_of(deps.config.geo_policy));
	unity_hub::Runtime hub(std::move(deps));

	notify::DiscordGatewayOptions gateway_options;
	if (const auto url = env.get("CONCORDIA_DISCORD_GATEWAY_URL")) gateway_options.url = *url;
	gateway_options.token = *token;
	gateway_options.intents = unity_hub::kHubIntents;
	gateway_options.warn = warn;
	gateway_options.on_dispatch = [&hub](const notify::GatewayDispatch& event) { hub.on_dispatch(event); };
	notify::DiscordGateway gateway(std::move(gateway_options));

	std::signal(SIGINT, on_signal);
	std::signal(SIGTERM, on_signal);
	const auto port = hub.start();
	gateway.start();
	warn("listening on 127.0.0.1:" + std::to_string(port) + " (geo policy " + policy + ")");
	while (!g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(200));
	gateway.stop();
	hub.stop();
	return 0;
}

} // namespace

int main() {
	try {
		return run();
	} catch (const std::exception& error) {
		warn(error.what());
		return 1;
	}
}
