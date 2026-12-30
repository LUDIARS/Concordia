// Domain: line-webhook-relay
#include "line_webhook/runtime.hpp"

#include "shared/secret_box.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

namespace concordia::line_webhook {

using lapilli::Json;
using lapilli::http::Responder;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

//受け口の作業の列 (転送で最大 5 秒待つので I/O の糸では答えない)
constexpr unsigned kLaneThreads = 4;
constexpr std::size_t kLaneQueue = 64;

ServerResponse plain_error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

} // namespace

std::string read_line_api_base(const EnvLookup& env) {
	const auto raw = env(kApiBaseEnv);
	const auto base = raw ? lapilli::text::js_trim(*raw) : std::string();
	if (base.empty()) return std::string(kLineApiBase);
	if (base.rfind("https://", 0) != 0 && base.rfind("http://127.0.0.1:", 0) != 0) {
		throw LineConfigError(std::string(kApiBaseEnv) + " must be https:// or http://127.0.0.1:<port> (tests)");
	}
	std::string out = base;
	while (!out.empty() && out.back() == '/') out.pop_back();
	return out;
}

std::optional<LineWebhookEnv> read_line_webhook_env(const EnvLookup& env) {
	const auto enabled = env(kEnableEnv);
	if (!enabled || lapilli::text::js_trim(*enabled) != "1") return std::nullopt;
	LineWebhookEnv config;
	config.api_base = read_line_api_base(env);
	return config;
}

Runtime::Runtime(std::unique_ptr<SettingsStore> settings, std::unique_ptr<TalkLinkStore> talk_links, const LineWebhookEnv& config, Log log)
	: settings_(std::move(settings)), talk_links_(std::move(talk_links)), log_(std::move(log)), lane_(kLaneThreads, kLaneQueue) {
	HubDeps deps;
	auto* settings_ptr = settings_.get();
	deps.targets = [this] { return targets(); };
	deps.secrets = [settings_ptr](const std::string& channel) { return read_channel_secrets(*settings_ptr, channel); };
	deps.relay_token = [settings_ptr](const std::string& service) { return read_relay_token(*settings_ptr, service); };
	deps.push_token_hash = [settings_ptr](const std::string& service) { return read_push_token_hash(*settings_ptr, service); };
	deps.push_enabled = [settings_ptr](const std::string& service) { return read_push_enabled(*settings_ptr, service); };
	deps.talk_links = talk_links_.get();
	deps.send_reply = make_reply_sender(config.api_base);
	deps.send_push = make_push_sender(config.api_base);
	deps.log = log_;
	hub_ = std::make_unique<LineHub>(std::move(deps));
}

Runtime::~Runtime() {
	stop();
}

std::vector<Target> Runtime::targets() {
	return read_targets(targets_setting());
}

std::optional<std::string> Runtime::targets_setting() {
	try {
		return settings_->get(std::string(kTargetsSettingKey));
	} catch (...) {
		return std::nullopt;
	}
}

void Runtime::write_targets_setting(const std::vector<std::string>& entries) {
	settings_->set(std::string(kTargetsSettingKey), lapilli::json::stringify(Json(entries)));
}

lapilli::http::Handler Runtime::wrap(lapilli::http::Handler next) {
	return [this, next = std::move(next)](ServerRequest&& request, Responder responder) {
		if (!is_line_hook_path(request.path)) {
			next(std::move(request), std::move(responder));
			return;
		}
		auto shared = std::make_shared<ServerRequest>(std::move(request));
		const auto* hub = hub_.get();
		const auto log = log_;
		const bool queued = lane_.post([hub, shared, responder, log] {
			HubResult result;
			try {
				result = hub->handle(*shared);
			} catch (const std::exception&) {
				//中身 (DB の文言など) はログに出さない
				log("line webhook failed (internal error) status=500");
				responder.send(plain_error(500, "internal_error"));
				return;
			}
			responder.send(std::move(result.response));
			if (result.after) {
				try {
					result.after();
				} catch (...) {
					log("line reply failed (internal error)");
				}
			}
		});
		if (!queued) {
			auto response = plain_error(503, "busy");
			lapilli::http::set_header(response.headers, "retry-after", "1");
			responder.send(std::move(response));
		}
	};
}

void Runtime::stop() {
	lane_.stop();
}

std::unique_ptr<Runtime> create_runtime(const EnvLookup& env, Log log, const std::string& key_file) {
	const auto config = read_line_webhook_env(env);
	if (!config) return nullptr;
	const auto db_path = env("CONCORDIA_DB_PATH");
	if (!db_path) throw LineConfigError(std::string(kEnableEnv) + "=1 requires CONCORDIA_DB_PATH (schema_meta / line_talk_links)");
	std::optional<std::string> key;
	try {
		const auto env_key = env("CONCORDIA_SECRET_KEY");
		key = shared::resolve_secret_key(env_key ? std::optional<std::string_view>(*env_key) : std::nullopt, key_file);
	} catch (const shared::SecretBoxError& error) {
		throw LineConfigError(error.what());
	}
	if (!key) {
		throw LineConfigError(std::string(kEnableEnv) + "=1 requires CONCORDIA_SECRET_KEY or " + key_file + " (the C++ version does not create a key)");
	}
	lapilli::sqlite::OpenOptions options;
	options.wal = true;
	options.busy_timeout_ms = 5000;
	try {
		auto settings = std::make_unique<SchemaMetaSettings>(lapilli::sqlite::Database::open(*db_path, options), shared::SecretBox(std::move(*key)));
		auto links = std::make_unique<SqliteTalkLinkStore>(lapilli::sqlite::Database::open(*db_path, options));
		return std::make_unique<Runtime>(std::move(settings), std::move(links), *config, std::move(log));
	} catch (const LineConfigError&) {
		throw;
	} catch (const std::exception& error) {
		throw LineConfigError(std::string("line webhook database: ") + error.what());
	}
}

} // namespace concordia::line_webhook
