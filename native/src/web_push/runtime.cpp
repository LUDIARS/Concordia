// Domain: session-message-webui
#include "web_push/runtime.hpp"

#include "web_push/notification.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <chrono>

namespace concordia::web_push {

namespace {

constexpr unsigned kLaneThreads = 1;
constexpr std::size_t kLaneQueue = 64;

std::int64_t now_seconds() {
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string report_text(const DeliveryReport& report) {
	return "attempted " + std::to_string(report.attempted) + ", delivered " + std::to_string(report.delivered) + ", removed " +
		std::to_string(report.removed) + ", failed " + std::to_string(report.failed);
}

} // namespace

std::optional<WebPushEnv> read_web_push_env(const EnvLookup& env) {
	const auto raw = env(kEnableEnv);
	const std::string enabled = raw ? lapilli::text::js_trim(*raw) : std::string();
	if (enabled.empty() || enabled == "0") return std::nullopt;
	if (enabled != "1") throw WebPushConfigError(std::string(kEnableEnv) + " must be 1 or 0");
	WebPushEnv config;
	if (const auto subject = env(kSubjectEnv)) {
		const auto trimmed = lapilli::text::js_trim(*subject);
		if (!trimmed.empty()) {
			if (!is_valid_vapid_subject(trimmed)) throw WebPushConfigError(std::string(kSubjectEnv) + " must be a mailto: or https: URL");
			config.subject = trimmed;
		}
	}
	if (const auto base = env(kTestEndpointBaseEnv)) {
		auto trimmed = lapilli::text::js_trim(*base);
		while (!trimmed.empty() && trimmed.back() == '/') trimmed.pop_back();
		if (!trimmed.empty()) {
			if (!is_valid_test_base(trimmed)) throw WebPushConfigError(std::string(kTestEndpointBaseEnv) + " must be http://127.0.0.1:<port> (tests)");
			config.policy.test_base = trimmed;
		}
	}
	return config;
}

Runtime::Runtime(std::unique_ptr<WebPushRepository> repo, VapidKeys keys, WebPushEnv config, Log log, Fetch fetch)
	: repo_(std::move(repo)),
	  config_(std::move(config)),
	  public_key_(lapilli::crypto::base64url_encode(keys.public_key)),
	  log_(std::move(log)),
	  service_(*repo_, PushSender(SenderOptions{std::move(keys), config_.subject, config_.policy, std::move(fetch), now_seconds}), now_seconds,
		  [this](const std::string& message) { log_(message); }),
	  lane_(kLaneThreads, kLaneQueue) {}

Runtime::~Runtime() { stop(); }

void Runtime::card_opened(const control_cards::ControlCard& card) {
	auto notification = card_opened_notification(card);
	if (!notification) return;
	const std::string id = card.id;
	const bool queued = lane_.post([this, notification = std::move(*notification), id] {
		try {
			const auto report = service_.notify(notification);
			if (report.attempted > 0) log_("web push for opened control card " + id + ": " + report_text(report));
		} catch (const std::exception&) {
			log_("web push for opened control card " + id + " failed");
		}
	});
	if (!queued) log_("web push for opened control card " + id + " dropped (busy)");
}

DeliveryReport Runtime::notify(const Notification& notification) {
	const auto report = service_.notify(notification);
	if (report.attempted > 0) log_("web push for control card " + notification.card_id + ": " + report_text(report));
	return report;
}

void Runtime::stop() { lane_.stop(); }

std::unique_ptr<Runtime> create_runtime(const EnvLookup& env, Log log, const std::optional<std::string>& db_path,
	const lapilli::sqlite::OpenOptions& open_options) {
	auto config = read_web_push_env(env);
	if (!config) return nullptr;
	if (!db_path) throw WebPushConfigError(std::string(kEnableEnv) + "=1 needs CONCORDIA_DB_PATH");
	std::unique_ptr<WebPushRepository> repo;
	WebPushRepository::StoredKeys stored;
	try {
		auto db = lapilli::sqlite::Database::open(*db_path, open_options);
		ensure_web_push_schema(db);
		repo = std::make_unique<WebPushRepository>(std::move(db));
		stored = repo->load_or_create_keys([] {
			auto keys = generate_vapid_keys();
			std::pair<std::string, std::string> out{lapilli::crypto::base64url_encode(keys.public_key),
				lapilli::crypto::base64url_encode(keys.private_key)};
			lapilli::crypto::cleanse(keys.private_key);
			return out;
		});
	} catch (const WebPushSchemaError& error) {
		throw WebPushConfigError(error.what());
	} catch (const lapilli::sqlite::Error& error) {
		throw WebPushConfigError(std::string("database: ") + error.what());
	}
	auto keys = decode_vapid_keys(stored.public_key, stored.private_key);
	lapilli::crypto::cleanse(stored.private_key);
	//作り直すと今の購読が全部使えなくなるので、読めない値は人が直すまで起動しない
	if (!keys) throw WebPushConfigError("stored VAPID keys in web_push_config are unreadable (not replaced)");
	if (stored.created) log("web push: generated new VAPID keys (stored in web_push_config)");
	if (config->policy.test_base) log("web push: TEST ONLY: plain-http push endpoints under " + *config->policy.test_base + " are allowed");
	return std::make_unique<Runtime>(std::move(repo), std::move(*keys), std::move(*config), std::move(log));
}

} // namespace concordia::web_push
