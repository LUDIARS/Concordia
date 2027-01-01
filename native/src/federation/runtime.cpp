// Domain: federation
#include "federation/runtime.hpp"

#include "shared/number_text.hpp"
#include "shared/secret_box.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <chrono>
#include <set>

namespace concordia::federation {

namespace {

//台帳の期限切れの見回りの間隔。貸出の長さ (5 分) より十分短くする
constexpr std::chrono::milliseconds kTaskTick{5000};

std::optional<std::uint16_t> parse_port(const std::optional<std::string>& raw) {
	if (!raw) return std::nullopt;
	const std::string text = lapilli::text::js_trim(*raw);
	if (text.empty() || text.size() > 5 || !std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) return std::nullopt;
	const int value = shared::require_integer<int>(text);
	if (value <= 0 || value >= 65536) return std::nullopt;
	return static_cast<std::uint16_t>(value);
}

} // namespace

std::optional<FederationEnv> read_federation_env(const EnvLookup& env) {
	if (env("CONCORDIA_FEDERATION_LISTEN") != std::optional<std::string>("1")) return std::nullopt;
	FederationEnv out;
	const auto port = parse_port(env("CONCORDIA_FEDERATION_LISTEN_PORT"));
	if (!port) throw FederationConfigError("CONCORDIA_FEDERATION_LISTEN=1 requires CONCORDIA_FEDERATION_LISTEN_PORT (no implicit default port)");
	out.port = *port;
	if (const auto host = env("CONCORDIA_FEDERATION_LISTEN_HOST")) {
		const std::string trimmed = lapilli::text::js_trim(*host);
		if (!trimmed.empty()) out.host = trimmed;
	}
	out.allow_any_remote = env("CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE") == std::optional<std::string>("1");
	const std::string list = env("CONCORDIA_FEDERATION_DEDICATED_RUNNERS").value_or("");
	std::size_t at = 0;
	while (at <= list.size()) {
		const std::size_t end = std::min(list.find(',', at), list.size());
		std::string id = lapilli::text::js_trim(std::string_view(list).substr(at, end - at));
		if (!id.empty()) out.dedicated_runner_ids.push_back(std::move(id));
		at = end + 1;
	}
	return out;
}

FederationRuntime::FederationRuntime(FederationEnv env, std::unique_ptr<SitesRepo> sites, std::function<void(const std::string&)> log, std::string hq_version,
	std::unique_ptr<TaskStore> tasks)
	: env_(std::move(env)), sites_(std::move(sites)), tasks_(std::move(tasks)), log_(std::move(log)) {
	const std::set<std::string> dedicated(env_.dedicated_runner_ids.begin(), env_.dedicated_runner_ids.end());
	TaskLedgerDeps ledger_deps;
	ledger_deps.send = [this](const std::string& id, const Frame& frame) { return listener_ && listener_->send(id, frame); };
	//専用ランナーは管制が登録した拠点だけ。失効した拠点は専用として扱わない
	ledger_deps.is_dedicated_runner = [this, dedicated](const std::string& id) { return dedicated.count(id) > 0 && sites_->is_active(id); };
	ledger_deps.log = log_;
	if (tasks_) {
		ledger_deps.saved = tasks_->load(log_);
		ledger_deps.save = [store = tasks_.get()](const std::vector<const LedgerTask*>& changed) { store->save(changed); };
		ledger_deps.forget = [store = tasks_.get()](const std::vector<std::string>& ids) { store->forget(ids); };
	}
	ledger_ = std::make_unique<TaskLedger>(std::move(ledger_deps));

	ListenerOptions options;
	options.host = env_.host;
	options.port = env_.port;
	options.allow_any_remote = env_.allow_any_remote;
	options.hq_version = std::move(hq_version);
	ListenerDeps deps;
	deps.verify_token = [this](const std::string& id, std::string_view token) { return sites_->verify_token(id, token); };
	deps.on_connected = [this](const HelloFrame& hello) {
		sites_->touch_connected(hello.site_id, hello.site_version, hello.platform);
		if (join_.on_connected && sites_->scope(hello.site_id)) join_.on_connected(hello.site_id);
		if (chat_.on_connected && sites_->allows(hello.site_id, "sessions")) chat_.on_connected(hello.site_id);
	};
	deps.on_seen = [this](const std::string& id) { sites_->touch_seen(id); };
	deps.on_task_frame = [this](const std::string& id, const Frame& frame) {
		//失効した拠点からのタスクのフレームは台帳へ入れない
		if (!sites_->is_active(id)) {
			if (log_) log_("federation task frame ignored for inactive site " + id);
			return;
		}
		//申請から入った拠点は、作業を任せるまで、空きの申告を見せるだけにする
		if (!sites_->allows(id, "tasks")) {
			const auto* claim = std::get_if<TaskClaimFrame>(&frame);
			if (claim) {
				const std::lock_guard lock(declared_mutex_);
				declared_[id] = claim->capacity;
			}
			if (log_ && (!claim || claim->capacity > 0)) log_("federation " + std::string(frame_type(frame)) + " not accepted: site " + id + " may only connect");
			return;
		}
		ledger_->handle_frame(id, frame);
	};
	deps.on_detached = [this](const std::string& id) {
		ledger_->detach(id);
		{
			const std::lock_guard lock(declared_mutex_);
			declared_.erase(id);
		}
		if (chat_.on_disconnected) chat_.on_disconnected(id);
	};
	deps.log = log_;
	listener_ = std::make_unique<FederationListener>(std::move(options), std::move(deps));
}

FederationRuntime::~FederationRuntime() { stop(); }

void FederationRuntime::set_chat_port(ChatPort port) {
	//口が動いていれば、ここで投げる (つなぎを差し替えない)
	listener_->set_chat_handler([this](const std::string& id, const Frame& frame) {
		if (chat_.on_frame && sites_->is_active(id) && sites_->allows(id, "sessions")) chat_.on_frame(id, frame);
	});
	chat_ = std::move(port);
}

void FederationRuntime::set_join_port(JoinPort port) {
	//ほかの方法で登録した拠点の資格は、公開の入り口では使えない (今までどおり tailnet から入る)
	listener_->set_public_side({.host = port.host, .port = port.port, .verify_token = [this](const std::string& id, std::string_view token) { return sites_->scope(id).has_value() && sites_->verify_token(id, token); }});
	join_ = std::move(port);
}

std::optional<int> FederationRuntime::declared_capacity(const std::string& site_id) const {
	const std::lock_guard lock(declared_mutex_);
	const auto found = declared_.find(site_id);
	return found == declared_.end() ? std::nullopt : std::optional(found->second);
}

std::uint16_t FederationRuntime::start() {
	const auto port = listener_->start();
	started_ = true;
	ticker_ = std::thread([this] {
		std::unique_lock lock(tick_mutex_);
		while (!tick_cv_.wait_for(lock, kTaskTick, [this] { return stopping_; })) {
			lock.unlock();
			try {
				ledger_->tick();
			} catch (const std::exception& error) {
				if (log_) log_(std::string("federation task tick failed: ") + error.what());
			}
			lock.lock();
		}
	});
	return port;
}

void FederationRuntime::stop() {
	if (!started_) return;
	{
		std::lock_guard lock(tick_mutex_);
		if (stopping_) return;
		stopping_ = true;
	}
	tick_cv_.notify_all();
	if (ticker_.joinable()) ticker_.join();
	listener_->stop();
}

std::unique_ptr<FederationRuntime> create_federation_runtime(const EnvLookup& env, std::function<void(const std::string&)> log,
	std::string hq_version, const std::string& key_file) {
	const auto config = read_federation_env(env);
	if (!config) return nullptr;
	const auto db_path = env("CONCORDIA_DB_PATH");
	if (!db_path) throw FederationConfigError("CONCORDIA_FEDERATION_LISTEN=1 requires CONCORDIA_DB_PATH (federation_sites)");
	std::optional<std::string> key;
	try {
		const auto env_key = env("CONCORDIA_SECRET_KEY");
		key = shared::resolve_secret_key(env_key ? std::optional<std::string_view>(*env_key) : std::nullopt, key_file);
	} catch (const shared::SecretBoxError& error) {
		throw FederationConfigError(error.what());
	}
	if (!key) throw FederationConfigError("CONCORDIA_FEDERATION_LISTEN=1 requires CONCORDIA_SECRET_KEY or " + key_file + " (the C++ version does not create a key)");
	lapilli::sqlite::OpenOptions options;
	options.wal = true;
	options.busy_timeout_ms = 5000;
	try {
		auto sites = std::make_unique<SitesRepo>(lapilli::sqlite::Database::open(*db_path, options), shared::SecretBox(std::move(*key)), [] {
			return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
		});
		return std::make_unique<FederationRuntime>(*config, std::move(sites), std::move(log), std::move(hq_version),
			std::make_unique<TaskStore>(lapilli::sqlite::Database::open(*db_path, options)));
	} catch (const FederationConfigError&) {
		throw;
	} catch (const std::exception& error) {
		throw FederationConfigError(std::string("federation database: ") + error.what());
	}
}

} // namespace concordia::federation
