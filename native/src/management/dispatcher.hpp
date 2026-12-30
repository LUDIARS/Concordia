// Domain: management
// 依頼の払い出しと結果の照合 (TS 版 src/management/{dispatcher,prompt}.ts。計画の決定 63、P9)。
// TS 版は Cc がセッションを起こしたが、C++ 版は連合のタスク台帳へ積み、台帳の状態を依頼へ写す (依頼窓口と同じ、決定 44):
//   台帳へ積む: launching (spawn_id = 台帳のタスク ID) → ランナーが受け取る: dispatched (session_id = ランナー ID)
//   → 済み: outcome_recorded (成果はランナーの結果の要約と URL)。受け取る前の失敗: launch_failed、後の失敗・人の判断・断り: execution_finished
// 依頼の文は AI (dots) が書いた物なので、台帳には未信頼の入力として積む (組織の専用ランナーだけが受け取る)。
// Thread-safety: 1 本の糸からだけ tick を呼ぶ
#pragma once
#include "federation/task_ledger.hpp"
#include "management/service.hpp"

#include <functional>
#include <optional>
#include <string>

namespace concordia::management {

struct DispatcherPorts {
	//台帳が無ければ空 (依頼は queued のまま待つ)
	std::function<std::string(const federation::SubmitTaskInput&)> submit;
	std::function<std::optional<federation::TaskView>(const std::string& task_id)> get;
	//遮断の知らせ。送れたら true
	std::function<bool(const std::string& text)> post_alert;
	std::function<void(const std::string&)> log;
};

//ランナーに渡す依頼文
std::string launch_brief(const Json& request, const Json& mission);

class Dispatcher {
public:
	Dispatcher(Service& service, DispatcherPorts ports) : service_(service), ports_(std::move(ports)) {}
	//走っている依頼を照合し、1 件だけ払い出し、溜まった遮断の知らせを 1 件送る
	void tick();

private:
	void reconcile(const Json& request);
	void launch_next();
	void flush_alert();

	Service& service_;
	DispatcherPorts ports_;
};

} // namespace concordia::management
