// Domain: chat-platforms
#include "slack/runtime.hpp"

#include "slack/slash.hpp"
#include "slack/text.hpp"

namespace concordia::slack {

namespace {

SlackApiConfig api_config(const SlackConfig& config, std::chrono::milliseconds connect, std::chrono::milliseconds total) {
	SlackApiConfig out;
	out.api_base = config.api_base;
	out.bot_token = config.bot_token;
	out.app_token = config.app_token;
	out.loopback = config.loopback;
	out.connect_timeout = connect;
	out.timeout = total;
	return out;
}

} // namespace

Runtime::Runtime(RuntimeOptions options)
	: options_(std::move(options)),
	  api_(api_config(options_.config, std::chrono::milliseconds(10000), std::chrono::milliseconds(15000)), options_.fetch),
	  quick_api_(api_config(options_.config, std::chrono::milliseconds(1000), std::chrono::milliseconds(1500)), options_.fetch) {
	if (!options_.log) options_.log = [](const std::string&) {};
}

Runtime::~Runtime() { stop(); }

void Runtime::start() {
	const std::lock_guard lock(socket_mutex_);
	if (!options_.config.socket_mode || socket_) return;
	lane_ = std::make_unique<http::SlowLane>(1, 16);
	SlackSocketOptions socket = options_.socket;
	socket.open_url = [this](std::string* why) { return api_.open_connection(why); };
	socket.on_slash = [this](const SlashEnvelope& envelope) { on_slash(envelope); };
	socket.on_event = on_event_;
	socket.warn = options_.log;
	socket_ = std::make_unique<SlackSocket>(std::move(socket));
	//ワークスペースを先に知っておく (失敗しても slash のときにもう一度聞く)
	lane_->post([this] {
		if (!team_id()) options_.log("slack: auth.test failed; /concordia is refused until the workspace is known");
	});
	socket_->start();
}

void Runtime::stop() {
	const std::lock_guard lock(socket_mutex_);
	//I/O の糸を止めてから列を止める (on_slash は止まるまで両方を使う)
	if (socket_) socket_->stop();
	if (lane_) lane_->stop();
	socket_.reset();
	lane_.reset();
}

bool Runtime::connected() const {
	const std::lock_guard lock(socket_mutex_);
	return socket_ && socket_->connected();
}

void Runtime::ack(const std::string& envelope_id) {
	const std::lock_guard lock(socket_mutex_);
	if (socket_) socket_->ack(envelope_id, std::nullopt);
}

std::optional<std::string> Runtime::team_id() {
	{
		std::lock_guard lock(team_mutex_);
		if (team_) return team_;
	}
	const auto identity = quick_api_.auth_test();
	if (!identity) return std::nullopt;
	std::lock_guard lock(team_mutex_);
	team_ = identity->team_id;
	return team_;
}

bool Runtime::post_reminder(const control_cards::ReminderInput& input) const {
	//個人のカード (持ち主付き) は共有の Hub のチャンネルに出さない (M7、Discord・Web Push と同じ)
	if (input.card.owner_user_id) return false;
	const auto sent = api_.post_message(options_.config.channel_id, neutralize(truncate_for_slack(input.text)));
	if (!sent.ok) {
		options_.log("control card reminder to slack failed card=" + input.card.id + ": " + sent.error);
		return false;
	}
	return true;
}

void Runtime::on_slash(const SlashEnvelope& envelope) {
	const auto received = std::chrono::steady_clock::now();
	const bool queued = lane_->post([this, envelope, received] {
		std::string text;
		if (std::chrono::steady_clock::now() - received > kSlashAnswerBudget) {
			text = neutralize(kSlashBusy);
		} else {
			SlashDeps deps;
			deps.channel_id = options_.config.channel_id;
			deps.team_id = [this] { return team_id(); };
			deps.read_stat = options_.read_stat;
			deps.read_prs = options_.read_prs;
			deps.warn = options_.log;
			text = decide_slash(deps, envelope);
		}
		socket_->ack(envelope.envelope_id, slash_payload(text));
	});
	if (!queued) {
		options_.log("slack slash command answered busy (queue full)");
		socket_->ack(envelope.envelope_id, slash_payload(neutralize(kSlashBusy)));
	}
}

} // namespace concordia::slack
