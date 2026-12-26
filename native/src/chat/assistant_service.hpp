// Domain: chat-platforms
// Cc の AI との会話の 1 往復 (計画の決定 83、spec/feature/cc-assistant-chat.md)。
//   - 発言を受けたら書いて返し、答えは裏の糸で作る。1 つの会話で同時に答えるのは 1 つ、全体では kThreads 本、待ちは kWaiting 件まで。
//   - AI は ai::Caller だけで呼ぶ (組織の API キーと予算)。道具は assistant_tools の 2 つで、本人の見える範囲で Cc の口を動かす。
//   - 1 度の発言で道具は 8 回まで、受けてから 3 分まで。使えない・尽きた・断られたときは、理由を知らせの文にして終える。
//   - 発言・答え・道具の結果はログに出さない。
// Thread-safety: thread-safe。connect は受付を始める前に 1 度だけ呼ぶ。stop は動いている往復が終わるのを待つ。
#pragma once
#include "ai/caller.hpp"
#include "chat/assistant_store.hpp"
#include "chat/assistant_tools.hpp"
#include "http/interface_routes.hpp"
#include "http/slow_lane.hpp"

#include <atomic>
#include <functional>
#include <optional>
#include <string>

namespace concordia::chat {

class AssistantService {
public:
	using Dispatch = std::function<lapilli::http::ServerResponse(const interfaces::Call&, const http::AssistantPerson&)>;
	struct Deps {
		ai::Caller* ai = nullptr;
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
		Dispatch dispatch;	//Routes::handle_assistant。Routes より先に作るので connect で入れてもよい
	};
	//store の途中のまま残った発言は、前の起動の物なので「途中で止まりました」にする
	AssistantService(AssistantStore& store, Deps deps);
	~AssistantService() { stop(); }

	void connect(Dispatch dispatch) { deps_.dispatch = std::move(dispatch); }
	//AI を使えない理由。使えるなら nullopt
	[[nodiscard]] std::optional<std::string> unavailable() const;
	[[nodiscard]] AssistantStore& store() { return store_; }

	struct Message {
		std::string owner;
		std::string thread_id;
		std::string request_id;
		std::string text;
	};
	AssistantStore::Begin send(const Message& message, const http::AssistantPerson& person);
	void tick();	//1 時間ごと: 30 日を過ぎた会話と、終わらせられなかった発言の片づけ
	void stop();

	static constexpr unsigned kThreads = 3;
	static constexpr int kWaiting = 6;

private:
	void answer(const Message& message, const http::AssistantPerson& person, std::int64_t deadline);

	AssistantStore& store_;
	Deps deps_;
	std::atomic<int> open_{0};	//動いている・待っている往復
	std::atomic<bool> stopping_{false};
	http::SlowLane lane_{kThreads, static_cast<std::size_t>(kThreads) + kWaiting};
};

} // namespace concordia::chat
