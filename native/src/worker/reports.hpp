// Domain: execution-worker
// 子が見た状態を、管制の写しへ送り続ける糸 (spec/feature/execution-worker.md 第 6 章)。既定は切。
//   自分の様子と、同じ PC の Nexus が申告した能力   出どころ worker
//   同じ PC の Revisor の PR                         出どころ revisor。設定した時だけ
// 管制への接続は増やさない。起動や結果の道とは別の糸なので、ここが止まっても仕事は進む。
// Thread-safety: thread-compatible
#pragma once
#include "chain/service_link.hpp"
#include "state_mirror/list_reporter.hpp"
#include "state_mirror/revisor_reporter.hpp"
#include "worker/capabilities.hpp"
#include "worker/control.hpp"
#include "worker/store.hpp"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace concordia::worker {

using AskRevisor = decltype(state_mirror::RevisorReporter::Ports::revisor);
//同じ PC の Revisor を、サービス間の接続で読む口
AskRevisor revisor_reader(const std::shared_ptr<chain::ServiceLink>& link, const chain::PeerPlace& place = {});
//管制へ封筒を 1 つ渡す口
state_mirror::PutState state_port(Control& control);

//子の様子の 1 件を作る。変わらない間は、前と同じ物を返す
class SelfState {
public:
	struct Parts {
		Control* control = nullptr;
		Store* store = nullptr;
		Capabilities* capabilities = nullptr;
		std::string worker;
		std::string version;
		std::string settings_hash;
		std::function<std::int64_t()> now_ms;
	};
	explicit SelfState(Parts parts) : parts_(std::move(parts)) {}
	//様子と、期限の内の能力
	std::vector<lapilli::Json> items();

private:
	Parts parts_;
	lapilli::Json body_;
	std::int64_t revised_at_ = 0;
};

class Reports {
public:
	struct Options {
		SelfState::Parts self;
		AskRevisor revisor{};	//空なら読まない
		std::function<void(const std::string&)> log;	//理由の語だけを渡す。中身も資格も渡さない
	};
	explicit Reports(Options options);
	~Reports();
	Reports(const Reports&) = delete;
	Reports& operator=(const Reports&) = delete;

private:
	using Step = std::function<state_mirror::ReportStep()>;
	void keep(const std::stop_token& stop, const char* source, std::chrono::milliseconds pause, const Step& step, const std::function<std::string()>& reason);

	std::function<void(const std::string&)> log_;
	SelfState self_;
	state_mirror::ListReporter list_;
	std::unique_ptr<state_mirror::RevisorReporter> revisor_;
	std::mutex mutex_;
	std::condition_variable_any wake_;
	std::vector<std::jthread> threads_;	//最後に作り、最初に止める
};

} // namespace concordia::worker
