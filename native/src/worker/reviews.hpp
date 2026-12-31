// Domain: execution-worker
// @implements SPEC-CC-REVIEW-RELAY-WORKER
// 管制に置かれた審査の頼みを、同じ PC の Revisor に渡し、結果を返す所 (spec/feature/review-relay.md)。
//   - 自分からは覚えない。どこまで進んだかは管制の台帳が持ち、毎回それを聞いて、その続きをする
//   - 頼むのは、枝を審査に出す (POST /v1/local-prs) と、審査のやり直し (POST /v1/local-prs/:id/retry) だけ。マージ・取り下げ・審査の飛ばしは作らない
//   - Revisor の鍵は、この PC の設定にだけある。管制へは送らず、ログにも書かない
//   - Revisor の断りの文も送らない (PC の中の場所を含みうる)。送るのは符号だけ
// Thread-safety: 作る・壊すは 1 本の糸から。頼みを扱うのは中の糸
#pragma once
#include "worker/control.hpp"

#include <lapilli/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace concordia::worker {

class Reviews {
public:
	//Revisor の答え。届いたか分からない時と、つながらない時は nullopt
	struct Said {
		int status = 0;
		lapilli::Json body;
	};
	//body が null なら GET
	using AskReviewer = std::function<std::optional<Said>(const std::string& path, const lapilli::Json& body)>;
	struct Options {
		Control* control = nullptr;
		AskReviewer revisor;
		std::function<void(const std::string&)> log;	//頼みの番号と符号だけ
		std::chrono::milliseconds active{5'000};	//頼みがある間、次に見るまで
		std::chrono::milliseconds idle{15'000};
		std::chrono::milliseconds longest{60'000};	//管制が受けない時の、間の上限
	};
	explicit Reviews(Options options);
	~Reviews();
	Reviews(const Reviews&) = delete;
	Reviews& operator=(const Reviews&) = delete;

private:
	void work(const std::stop_token& stop);
	//開いている頼みを、それぞれ 1 歩ずつ進める。頼みがあったか。管制が渡さなければ nullopt
	std::optional<bool> step(const std::stop_token& stop);
	void advance(const lapilli::Json& order);
	void start(const lapilli::Json& order);
	void ask(const lapilli::Json& order, const std::string& before);
	void follow(const lapilli::Json& order);
	//PR 1 件。読めなければ nullopt。無ければ頼みを閉じて nullopt
	std::optional<lapilli::Json> read(const lapilli::Json& order, const std::string& local_pr);
	void accept(const lapilli::Json& order, const lapilli::Json& pr);
	void fail(const lapilli::Json& order, const std::string& reason);
	std::optional<ControlAnswer> tell(const lapilli::Json& order, const char* op, lapilli::Json more);

	Options options_;
	std::string refused_;	//最後に記録した、管制が渡さない理由
	std::mutex mutex_;
	std::condition_variable_any wake_;
	std::jthread thread_;	//最後に作り、最初に止める
};

//同じ PC の Revisor。base は parse_revisor_url の物、token は Revisor の workflow token (秘匿値)
Reviews::AskReviewer local_reviewer(std::string base, std::string token, std::shared_ptr<const std::atomic<bool>> stopping);

} // namespace concordia::worker
