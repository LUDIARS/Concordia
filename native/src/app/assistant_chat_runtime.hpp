// Domain: runtime-orchestration
// Cc の AI との会話の組み立てと寿命 (計画の決定 83)。旗 CONCORDIA_ASSISTANT_CHAT=1 のときだけ作る。
// 道具が使う Routes は後からできるので、受付を始める前に connect で結ぶ。
// Thread-safety: 1 本の糸で作って止める。
#pragma once
#include "chat/assistant_service.hpp"
#include "config/env.hpp"
#include "http/assistant_chat_routes.hpp"
#include "http/routes.hpp"
#include "shared/periodic.hpp"

#include <functional>
#include <string>

namespace concordia::app {

//旗を読む。入なのに要る物が欠けていれば std::runtime_error (起動しない)
bool assistant_chat_enabled(const config::Env& env);

struct AssistantChatRuntimeDeps {
	lapilli::sqlite::Database db;
	ai::Caller* ai;
	std::function<void(const std::string&)> log;
};

class AssistantChatRuntime {
public:
	//表を整える。DB の失敗は例外
	explicit AssistantChatRuntime(AssistantChatRuntimeDeps deps);
	~AssistantChatRuntime() { stop(); }

	[[nodiscard]] http::AssistantChatRouteDeps routes() { return {&service_, log_}; }
	void connect(const http::Routes& routes);
	void start() { sweeper_.start(); }
	//動いている往復が終わるのを待つ。AI の呼び出しを先に止めてから呼ぶ
	void stop();

private:
	std::function<void(const std::string&)> log_;
	chat::AssistantStore store_;
	chat::AssistantService service_;
	shared::Periodic sweeper_;
};

} // namespace concordia::app
