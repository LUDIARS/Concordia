// Domain: runtime-orchestration
// 動いているセッションとの会話 (計画の決定 83) の組み立て。連合の口・中継・画面の口をつなぎ、1 秒ごとに期限を見る。
//   CONCORDIA_SESSION_CHAT=1    点ける (既定は切)。CONCORDIA_FEDERATION_LISTEN=1 と CONCORDIA_NEXUS_OWNERS が要る
//   CONCORDIA_ASSISTANT_CHAT=1  Cc の AI との会話も点ける (既定は切)。CONCORDIA_SESSION_CHAT=1 が要る。相手は本人の Nexus が開くセッションで、Cc は AI を呼ばない
// 本文はメモリだけで、DB にも記録にも書かない。
// Thread-safety: 作る・connect・start・stop は起動と停止の糸から。つないだ口はどの糸からも呼べる (SessionChatRelay が守る)。
#pragma once
#include "config/env.hpp"
#include "federation/runtime.hpp"
#include "http/routes.hpp"
#include "interfaces/assistant_passes.hpp"
#include "nexus/session_chat.hpp"
#include "shared/periodic.hpp"

#include <functional>
#include <memory>
#include <string>

namespace concordia::app {

class SessionChatRuntime {
public:
	using Log = std::function<void(const std::string&)>;

	//旗の値が誤りなら std::invalid_argument
	SessionChatRuntime(const config::Env& env, Log log);
	~SessionChatRuntime() { stop(); }

	//deps.nexus・deps.work・deps.federation_sites を組み終えた後、連合の口を開く前に 1 度だけ呼ぶ。
	//旗が立っているのに連合の口か持ち主の対応が無ければ std::runtime_error。sso は公開ホストの SSO があるか (無いと誰も使えない)
	void connect(http::RouteDeps& deps, federation::FederationRuntime* federation, bool sso);
	void start();
	void stop();	//期限の見回りを止める。待っている要求は無い

private:
	bool enabled_ = false;
	bool assistant_ = false;
	Log log_;
	std::shared_ptr<interfaces::AssistantPasses> passes_;
	std::shared_ptr<nexus::SessionChatRelay> relay_;	//連合の口が止まるまで生かす
	std::unique_ptr<shared::Periodic> ticker_;
};

} // namespace concordia::app
