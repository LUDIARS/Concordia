#include "unity_hub/runtime.hpp"

namespace concordia::unity_hub {

namespace {

constexpr std::chrono::seconds kTokenWatch{2};
constexpr std::chrono::seconds kSpecLoop{30};
constexpr int kSpecsPerRound = 20;
//ほかのプロセスが失効の時刻を決めてから書き終えるまでの遅れを見込む
constexpr std::int64_t kRevokeOverlapMs = 10'000;
constexpr std::size_t kDeliveryQueue = 1000;

std::vector<std::string> column(const std::vector<HubProject>& projects, std::string HubProject::* field) {
	std::vector<std::string> out;
	for (const auto& project : projects) out.push_back(project.*field);
	return out;
}

} // namespace

Runtime::Runtime(RuntimeDeps deps)
	: deps_(std::move(deps)),
	  store_(*deps_.store),
	  guild_(deps_.discord, {*deps_.config.guild_id, deps_.config.bug_report_channel_id, deps_.config.notify_user_id, deps_.now_ms}),
	  services_(deps_.find_service, deps_.fetch),
	  praeforma_(services_, deps_.config.praeforma_web_url),
	  boards_(deps_.config.boards, deps_.env, deps_.fetch),
	  github_(deps_.gh),
	  sprints_(deps_.actio, deps_.binding_of, column(deps_.config.projects, &HubProject::code), deps_.config.actio_web_url),
	  specs_({&store_, &praeforma_, &github_, deps_.config.spec_repos, deps_.now_ms, deps_.new_uuid, deps_.warn}),
	  methods_({*deps_.config.guild_id, column(deps_.config.projects, &HubProject::code), column(deps_.config.projects, &HubProject::breviarium_project),
		  deps_.config.actio_users, deps_.config.report_repos, &store_, &guild_, &services_, &boards_, &sprints_, &specs_, &github_}),
	  authenticator_(store_, [this](const std::string& user_id) { return guild_.member(user_id); }, deps_.now_ms),
	  geo_({deps_.config.allowed_countries, deps_.config.geo_policy, &store_, &guild_, deps_.now_ms, deps_.warn}),
	  session_deps_{&authenticator_, &geo_, &registry_, &methods_, &store_, deps_.now_ms},
	  reports_(session_deps_),
	  checked_ms_(deps_.now_ms()),
	  delivery_(1, kDeliveryQueue),
	  token_watch_("glab token watch", kTokenWatch, [this] { close_ended_tokens(); }, deps_.warn),
	  spec_loop_("glab spec drafts", kSpecLoop, [this] { draft_specs(); }, deps_.warn),
	  server_({"127.0.0.1", *deps_.config.port, deps_.auth_timeout},
		  {[this] {
			   return Json{{"ok", true}, {"service", "concordia-glab-unity-hub"}, {"connections", registry_.size()}, {"geoPolicy", name_of(deps_.config.geo_policy)}};
		   },
			  [this](Session::Socket socket, Origin origin, std::optional<std::string> authorization) {
				  return std::make_shared<Session>(session_deps_, std::move(socket), std::move(origin), std::move(authorization));
			  },
			  [this](const Origin& origin, const std::optional<std::string>& authorization, const std::string& body) {
				  return reports_.handle(origin, authorization, body);
			  },
			  deps_.warn}) {}

std::uint16_t Runtime::start() {
	const auto port = server_.start();
	token_watch_.start();
	spec_loop_.start();
	return port;
}

void Runtime::stop() {
	token_watch_.stop();
	spec_loop_.stop();
	delivery_.stop();
	registry_.close_all(kCloseGoingAway, "server shutting down");
	server_.stop();
}

void Runtime::on_dispatch(const notify::GatewayDispatch& event) {
	guild_.observe(event);
	if (auto left = guild_.departed_user(event)) {
		delivery_.post([this, user = std::move(*left)] { registry_.close_user(user); });
		return;
	}
	if (auto message = guild_.message_of(event); message && registry_.size() > 0) {
		if (!delivery_.post([this, message = std::move(*message)] { registry_.deliver(message.channel_id, message.message, methods_); })) {
			deps_.warn("glab message was not delivered: too many are waiting");
		}
	}
}

void Runtime::close_ended_tokens() {
	const auto now = deps_.now_ms();
	const auto revoked = store_.revoked_between(checked_ms_ - kRevokeOverlapMs);
	const auto expired = store_.expired_between(checked_ms_, now);
	checked_ms_ = now;
	if (!revoked.empty()) registry_.close_tokens(revoked, "token revoked");
	if (!expired.empty()) registry_.close_tokens(expired, "token expired");
}

void Runtime::draft_specs() {
	for (int i = 0; i < kSpecsPerRound && specs_.process_next(); ++i) {
	}
}

} // namespace concordia::unity_hub
