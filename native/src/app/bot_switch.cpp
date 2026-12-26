// Domain: runtime-orchestration
#include "app/bot_switch.hpp"

namespace concordia::app {

using lapilli::json::Json;

Json BotActionResult::json() const {
	Json out{{"ok", ok}, {"status", status}};
	if (error) out["error"] = *error;
	return out;
}

BotSwitch::BotSwitch(Open open) : open_(std::move(open)) {}

BotActionResult BotSwitch::remember(BotActionResult result) {
	last_status_ = result.status;
	last_error_ = result.ok ? std::nullopt : result.error;
	return result;
}

BotActionResult BotSwitch::start_locked() {
	if (!open_) return {true, "disabled", std::nullopt};
	if (connection_) return {true, "already_running", std::nullopt};
	try {
		connection_ = open_();
	} catch (const std::exception& error) {
		return {false, "error", error.what()};
	}
	if (!connection_) return {true, "disabled", std::nullopt};
	return {true, "started", std::nullopt};
}

BotActionResult BotSwitch::stop_locked() {
	if (!connection_) return {true, "already_stopped", std::nullopt};
	connection_.reset();
	return {true, "stopped", std::nullopt};
}

BotActionResult BotSwitch::start() {
	const std::lock_guard lock(mutex_);
	return remember(start_locked());
}

BotActionResult BotSwitch::stop() {
	const std::lock_guard lock(mutex_);
	return remember(stop_locked());
}

BotActionResult BotSwitch::restart() {
	const std::lock_guard lock(mutex_);
	const auto stopped = stop_locked();
	auto started = start_locked();
	if (started.ok && started.status == "started" && stopped.status == "stopped") started.status = "restarted";
	return remember(std::move(started));
}

Json BotSwitch::status() const {
	const std::lock_guard lock(mutex_);
	return Json{{"running", connection_ != nullptr}, {"embedded_enabled", available()}, {"last_status", last_status_},
		{"last_error", last_error_ ? Json(*last_error_) : Json(nullptr)}};
}

} // namespace concordia::app
