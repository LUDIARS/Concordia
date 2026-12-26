// Domain: service-deployed-notify
// 配備・リリース・パッケージ更新の知らせを受け付ける所。C++ 版だけにある。
//   - 受けた知らせを控え (notice_inbox) に書いてから、裏の糸で配る。待つのは 1 秒まで。過ぎたら「受け付けた」とだけ答える
//   - 答えた後に落ちても、次の起動で続きを配る。1 日を過ぎた物は配らずに捨てる
//   - 「受け付けた」と答えた知らせで届かなかった宛先には、間を置いて 3 回まで送り直す (送る側は失敗を知らないため)。
//     結果まで答えた知らせは、今までどおり、送る側が同じ知らせを送り直せば残りだけに届く
#pragma once
#include "deploy/ledgers.hpp"
#include "deploy/runtime.hpp"

#include <lapilli/json.hpp>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace concordia::deploy {

inline constexpr const char* kDeployedNotice = "service-deployed";
inline constexpr const char* kReleaseNotice = "release-published";
inline constexpr const char* kPackageNotice = "package-updates";

struct NoticeAnswer {
	int status = 202;
	lapilli::Json body;
	bool left = false;	//届かなかった宛先がある
};

//知らせ 1 つを終わりまで配る。本文が合わなければ nullopt
std::optional<NoticeAnswer> run_notice(DeployNoticeRuntime& runtime, const std::string& kind, const lapilli::Json& body,
	const std::function<void(const std::string&)>& log);
//本文の形だけを見る
bool is_notice(const std::string& kind, const lapilli::Json& body);

struct NoticeDeskOptions {
	std::chrono::milliseconds wait{1000};	//送ってきた相手を待たせる長さ
	std::array<std::chrono::milliseconds, 3> retry_after{std::chrono::minutes(1), std::chrono::minutes(5), std::chrono::minutes(30)};
	std::int64_t keep_ms = 86400000;
	std::size_t threads = 4;	//遅い宛先のある知らせが、ほかを待たせない数
};

//Thread-safety: thread-safe。run は糸から並んで呼ぶ
class NoticeDesk {
public:
	using Run = std::function<std::optional<NoticeAnswer>(const std::string& kind, const lapilli::Json& body)>;
	NoticeDesk(NoticeDeskOptions options, DeployLedgers* ledgers, std::function<std::int64_t()> now_ms, Run run, std::function<void(const std::string&)> log);
	~NoticeDesk();
	NoticeDesk(const NoticeDesk&) = delete;
	NoticeDesk& operator=(const NoticeDesk&) = delete;

	//控えに書いて配り始める。wait までに終われば、その答え。終わらなければ nullopt。控えに書けなければ throw
	std::optional<NoticeAnswer> submit(const std::string& kind, const lapilli::Json& body);
	//前の回の残りを配り始める。起動の時に一度だけ呼ぶ
	void resume();
	//待っている人を起こし、配っている 1 件ずつの終わりを待って糸を止める。残りは次の起動で配る。重ねて呼んでよい
	void stop();

private:
	struct Job;

	void work();
	void push(const std::shared_ptr<Job>& job);
	void deliver(const std::shared_ptr<Job>& job);

	const NoticeDeskOptions options_;
	DeployLedgers* const ledgers_;
	const std::function<std::int64_t()> now_ms_;
	const Run run_;
	const std::function<void(const std::string&)> log_;
	std::mutex mutex_;
	std::condition_variable changed_;	//仕事が増えた・終わった・止める
	bool stopping_ = false;
	std::vector<std::shared_ptr<Job>> waiting_;
	std::vector<std::jthread> threads_;
};

} // namespace concordia::deploy
