// Domain: runtime-orchestration
#include "app/private_rooms_runtime.hpp"

namespace concordia::app {

namespace {

lapilli::sqlite::Database prepared(const std::function<lapilli::sqlite::Database()>& open, void (*ensure)(lapilli::sqlite::Database&)) {
	auto db = open();
	ensure(db);
	return db;
}

} // namespace

PrivateRooms::PrivateRooms(PrivateRoomsDeps deps)
	: deps_(std::move(deps)),
	  config_(prepared(deps_.open_db, notify::ensure_discord_config_schema)),
	  reports_(prepared(deps_.open_db, private_rooms::ensure_report_schema), deps_.clock),
	  hideouts_(prepared(deps_.open_db, private_rooms::ensure_hideout_schema)),
	  service_(hideouts_, private_rooms::hideout_port({deps_.guild, category(private_rooms::kHideoutCategoryKey), deps_.roster, deps_.log}), deps_.guild->id(), deps_.log),
	  tick_("private rooms", std::chrono::seconds(30), [this] { work(); }, deps_.log, true) {}

private_rooms::CategoryMemory PrivateRooms::category(const char* key, const char* fallback) {
	return {[this, key, fallback] {
				auto id = config_.get(key);
				return id || !fallback ? id : config_.get(fallback);
			},
		[this, key](const std::string& id) { config_.set(key, id); }};
}

http::PrivateChannelRouteDeps PrivateRooms::routes() {
	return {&reports_, deps_.default_viewer, [this] { tick_.trigger(); }};
}

notify::SlashCommand PrivateRooms::command() {
	return private_rooms::hideout_command(service_, [this](std::function<void()> job) { return lane_.post(std::move(job)); }, deps_.log);
}

void PrivateRooms::work() {
	if (!recovered_) {
		recovered_ = true;
		service_.recover();
	}
	reports_.provision_pending(*deps_.guild, category(private_rooms::kPrivateCategoryKey, private_rooms::kLegacyPrivateCategoryKey), deps_.log);
}

void PrivateRooms::start() { tick_.start(); }

void PrivateRooms::stop() {
	tick_.stop();
	lane_.stop();
}

} // namespace concordia::app
