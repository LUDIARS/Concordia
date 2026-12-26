// Domain: gen5-flow
// 送り手が LLM の作業を配分に出す口 (C++ 版だけ、計画の決定 21)。
// Cc は LLM を起動しない。作業はタスク台帳に積み、Nexus か組織のランナーが引き取る。
// gen5 は federation に依らないよう、この口だけを見る (つなぐのは main)。
#pragma once
#include <optional>
#include <string>

namespace concordia::gen5 {

struct DistributedTaskRequest {
	std::string project;	//ランナーが作業ディレクトリを引く名前 (登録コード)
	std::string provider;
	std::string brief;
};

struct DistributedTaskStatus {
	enum class State {
		Pending,	//配る前か作業中
		Done,	//作業が済んだ (精査で済んでいたと言われたときも)
		Failed,	//作業が失敗した
		Refused,	//精査で断られたか、人の判断が要ると言われた
	};
	State state = State::Pending;
	std::string summary;	//結果の要約か、精査の理由
};

class TaskDistributor {
public:
	virtual ~TaskDistributor() = default;
	//積んだタスクの ID
	virtual std::string submit(const DistributedTaskRequest& request) = 0;
	//知らない ID (管制が再起動して台帳が消えた) なら nullopt
	virtual std::optional<DistributedTaskStatus> status(const std::string& task_id) const = 0;
};

} // namespace concordia::gen5
