// Domain: runtime-orchestration
#include "app/assistant_chat_runtime.hpp"

#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <stdexcept>

namespace concordia::app {

bool assistant_chat_enabled(const config::Env& env) {
	if (!config::read_switch(env, "CONCORDIA_ASSISTANT_CHAT")) return false;
	if (!config::read_switch(env, "CONCORDIA_AI")) throw std::runtime_error("CONCORDIA_ASSISTANT_CHAT=1 needs CONCORDIA_AI=1");
	if (!env.get("CONCORDIA_DB_PATH")) throw std::runtime_error("CONCORDIA_ASSISTANT_CHAT=1 needs CONCORDIA_DB_PATH");
	return true;
}

AssistantChatRuntime::AssistantChatRuntime(AssistantChatRuntimeDeps deps)
	: log_(std::move(deps.log)), store_(std::move(deps.db), org::Clock{shared::now_ms, shared::random_uuid}), service_(store_, {deps.ai, shared::now_ms, log_, {}}),
	  sweeper_("assistant chat sweep", std::chrono::hours(1), [this] { service_.tick(); }, log_, true) {}

void AssistantChatRuntime::connect(const http::Routes& routes) {
	service_.connect([&routes](const interfaces::Call& call, const http::AssistantPerson& person) { return routes.handle_assistant(call, person); });
}

void AssistantChatRuntime::stop() {
	service_.stop();
	sweeper_.stop();
}

} // namespace concordia::app
