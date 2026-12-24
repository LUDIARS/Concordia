// Domain: team-discussion-conversation
// @spec チーム相談のファシリテーション / Notion の資料を参照する返信
// 議論の中の質問に、設定した資料から返事をする (TS 版 src/team-discussion-conversation/answer-question.ts。計画の決定 71、P9-11)。
//   - 投稿ごとの判定と下書きは並べて進め、送るのはチャンネルごとに受け取った順・60 秒おき
//   - 送る直前に、投稿が変わっていないか・設定と所有が同じかを確かめ直す
//   - 返事ができないとき (判定・資料・AI の失敗、資料に無い引用) は送らず、記録に残す
// Thread-safety: thread-safe。pump は 1 本の糸から呼ぶ
#pragma once
#include "discussion/answer.hpp"
#include "discussion/facilitator.hpp"
#include "discussion/store.hpp"

#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::discussion {

//元の投稿への操作。失敗は投げる
struct AnswerDelivery {
	std::function<void(const std::string& emoji)> react;
	std::function<bool()> recheck;
	std::function<std::string(const std::string& content)> reply;	//送った投稿の ID
};

struct AnswererPorts {
	std::function<std::optional<Sources>(const std::string& team_id)> sources_for_team;	//設定が壊れていれば投げる
	std::function<std::vector<Material>(const Sources& sources, const std::string& question, const std::function<bool()>& still_eligible)> read_notion;
	std::function<std::vector<Material>(const Sources& sources, const std::string& question)> read_local;
	std::function<RunResult(const std::string& prompt, const std::optional<Json>& schema)> run;
	std::function<bool(const std::string& team_id)> owns_team;
	std::function<void(const std::string&)> warn;
	std::function<std::int64_t()> now;
	std::function<bool(std::function<void()>)> post;	//判定と下書きの列。積めなければ false
	std::function<void()> wake;	//送る物が増えた (pump を呼んでほしい)
};

class Answerer {
public:
	Answerer(DiscussionStore& store, AnswererPorts ports) : store_(store), ports_(std::move(ports)) {}

	void receive(const QuestionPost& post, AnswerDelivery delivery);
	//送れる物を送る。間隔を待っている物があれば、次に呼ぶまでの時間
	std::optional<std::chrono::milliseconds> pump();
	void stop() { stopping_ = true; }	//新しい受け付け・待ち・下書きを止める。送っている物の受領は残す

private:
	struct Item {
		QuestionPost post;
		AnswerDelivery delivery;
		Sources sources;
		enum class State { working, ready, done } state = State::working;	//mutex_ の中で触る
		std::string content;
	};
	bool still_eligible(const Item& item) const;
	void prepare(Item& item);
	//待つ時間。0 なら終わった
	std::int64_t send(Item& item);
	void warn(const Item& item, const std::string& stage) const;

	DiscussionStore& store_;
	AnswererPorts ports_;
	std::atomic<bool> stopping_{false};
	std::mutex mutex_;
	std::map<std::string, std::deque<std::shared_ptr<Item>>> channels_;	//受け取った順
};

} // namespace concordia::discussion
