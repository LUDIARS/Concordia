// Domain: knowledge-flow
// 記事を 1 件ずつ進める (TS 版 src/knowledge-flow/{article-worker,article-stages,stage-delegation}.ts。計画の決定 71、P9-13)
//   本文の取得 → 本文の重複の確認 → 裏付けの検索 (支持) → (反例) → 評価 → 引用の照合 → レビュー待ち
//   - 記事の Actio のタスクが進み具合の正本。人が blocked にすれば止まり、open に戻せば数え直す
//   - TS 版は段ごとに CLI のセッションへ委託した。C++ 版は取得を Cc が行い、検索と評価は 1 回ずつ「考える仕事」として頼む (thinking/desk.hpp)
//   - 答えを待つ間は advance をすぐ終える。次の advance で同じ記事の続きから見に行き、先にほかの記事は始めない
//   - 考える仕事を委託しているときは、答えまで何時間も待つことがある。受ける環境が無くても保留にせず、その段で待ち、待っている理由を記事に書く。
//     待つ間に人がタスクを止めたら、頼んだ仕事もやめる
//   - 済んだ段の結果は表に残し、失敗の後のやり直しで同じ呼び出しを払い直さない
//   - 失敗は 30 秒おきに 4 回まで。使えないと分かっている物 (AI が切れている・鍵が無い・X の投稿) は、理由を知らせてすぐ保留にする
// Thread-safety: advance は 1 本の糸から呼ぶ
#pragma once
#include "knowledge/store.hpp"
#include "thinking/desk.hpp"

#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace concordia::knowledge {

//記事のタスク (Actio)。失敗は投げる
struct ArticleTask {
	std::string reference;	//actio:<ID>
	std::string status;	//Actio の側の状態 (open・in_progress・blocked・done など)
};
struct TaskPorts {
	//記事の番号で決まるタスクを返す。無ければ作る
	std::function<ArticleTask(std::int64_t article_id, const std::string& url, const std::string& source)> ensure;
	std::function<std::string(const std::string& reference)> status;
	std::function<void(const std::string& reference, const std::string& status)> set_status;	//pending・delegated・done・blocked
};

struct Fetched {
	std::optional<Page> page;
	std::string reason;	//読めなかった理由
	bool unavailable = false;	//やり直しても直らない (鍵が無いなど)
};

struct WorkerPorts {
	TaskPorts tasks;
	std::function<Fetched(const std::string& url)> fetch;
	std::function<std::optional<thinking::Reply>(const thinking::Work&)> ask;	//まだなら nullopt
	org::Clock clock;
	thinking::Desk* delegate = nullptr;	//ask の先が環境への委託なら、その口
};

class Worker {
public:
	Worker(org::Store& store, WorkerPorts ports) : store_(store), ports_(std::move(ports)) {}
	//1 件を進められる所まで進める。Actio の失敗は投げる (30 秒後にもう一度)
	void advance();

private:
	struct Job {
		std::int64_t id = 0;
		std::string url;
		std::string task_ref;
		std::int64_t attempts = 0;
		std::int64_t generation = 0;
	};
	struct Prior {
		std::size_t total = 0;
		Json items = Json::array();	//比べる過去の採用記事 (8 件まで)
	};
	[[nodiscard]] std::int64_t now_sec() const { return ports_.clock.now_ms() / 1000; }
	void send_status();
	std::optional<Job> next_job();
	bool runnable(Job& job);
	bool still_wanted(const Job& job);
	void show_waiting(const Job& job, const std::string& step);
	void process(const Job& job);
	template <class Run>
	Json stage(const Job& job, const std::string& name, Run&& run);
	Page read_notion(const Job& job, const std::string& page_id);	//環境に読ませる。まだなら Waiting を投げる
	thinking::Reply ask(const Job& job, const std::string& stage, thinking::Work work);
	Prior prior_adoptions(std::int64_t id, const Page& article);
	void fail(const Job& job, const std::string& why, bool hold);

	org::Store& store_;
	WorkerPorts ports_;
	std::optional<Job> waiting_;	//答えを待っている記事
	std::pair<std::string, std::string> asked_;	//最後に頼んだ仕事 (feature・key)
	std::string shown_;	//記事に書いた、待っている理由
	std::int64_t check_at_ = 0;	//次にタスクの状態を見直す時刻 (秒)
};

} // namespace concordia::knowledge
