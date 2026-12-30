// Domain: knowledge-search
// ナレッジ検索の手順 (TS 版 src/knowledge-search/{search-use-case,tagger,trial,runtime}.ts。計画の決定 71、P9-13)
//   - 要求を保存 → 受付の返信 → 検索 → (0 件なら終わり) → 生成 → まとめの投稿と HTML の添付
//   - 同じ要求 (Slack の送り直し) は何もしない。返信の失敗は記録するだけで、送り直さない
//   - 回答 (sonnet) とタグ付け (haiku) は「考える仕事」として頼み、advance が答えを受け取って続きを進める。使えないときは理由と見つかった資料を返す
//   - 考える仕事を委託しているとき (delegated) は、答えまで長く待つことがある。見つかった資料を先に返し、まとめは後から足す。
//     待っている検索は表に残し、管制が上げ直しても restore で続ける
//   - 「セッションを起動して試す」は連合のタスク台帳に積む。Cc はセッションを起こさない
// Thread-safety: thread-safe。search は答えを待たない
#pragma once
#include "knowledge_search/answer.hpp"
#include "knowledge_search/store.hpp"
#include "thinking/desk.hpp"

#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::knowledge_search {

//返信先
struct ReplyPort {
	std::function<void(const std::string& text, std::optional<std::int64_t> trial_request_id)> post;	//失敗は投げる
	std::function<void(const std::string& filename, const std::string& html, const std::string& comment)> attach_html;	//失敗は投げる
	std::function<Json()> where = {};	//上げ直した後に、同じ所へ返すための控え。無ければ控えない
};

struct SearchInput {
	std::string request_key;
	std::string channel;
	std::optional<std::string> thread;
	std::optional<std::string> user_id;
	Command command;
};
struct SearchOutcome {
	std::string state;	//duplicate・usage・no_hits・answered・failed
	std::string text;	//最後の返信
};
//最後の返信が決まったときに 1 度だけ呼ぶ
using SearchDone = std::function<void(const SearchOutcome&)>;

struct ServicePorts {
	std::function<std::optional<thinking::Reply>(const thinking::Work&)> ask;	//まだなら nullopt
	std::function<std::string(const std::string&)> escape;	//検索語・題などを返信に入れるときの整え
	std::function<std::string(const std::string& prompt)> submit_trial;	//台帳へ積み、仕事の番号を返す。失敗は投げる
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
	bool delegated = false;	//ask の先が環境への委託
};

class Service {
public:
	Service(org::Store& store, ServicePorts ports) : store_(store), ports_(std::move(ports)) {}

	//受け付けて探し、当たればまとめを頼む。受け付けられなければ投げる
	void search(const SearchInput& input, const ReplyPort& reply, const SearchDone& done = {});
	//前の起動で答えを待っていた検索を続ける。open は、控え (ReplyPort::where) から返信先を作る
	struct Reopened {
		ReplyPort reply;
		SearchDone done;
	};
	void restore(const std::function<Reopened(const Json& where)>& open);
	//タグの無い文書を 3 件まで、次に付ける物として選ぶ。前の分が残っていれば選び直さない
	void start_tagging();
	//頼んだ答えを見に行き、来ていれば続きを進める。タグを付けた数
	int advance();
	//押した人に見せる文
	std::string trial(std::int64_t request_id, bool authorized);

private:
	[[nodiscard]] std::int64_t now_sec() const { return ports_.now_ms() / 1000; }

	//まとめの答えを待っている検索
	struct Pending {
		std::int64_t id = 0;
		std::string query;
		std::string name;	//返信の頭に付ける名前
		std::vector<CorpusDoc> ranked;
		ReplyPort reply;
		SearchDone done;
		thinking::Work work;
	};
	static thinking::Work summary_work(std::int64_t id, const std::string& query, const std::vector<CorpusDoc>& ranked);
	void post(std::int64_t id, const ReplyPort& reply, const std::string& text, std::optional<std::int64_t> trial = std::nullopt) const;
	void finish(std::int64_t id, const std::string& state, std::size_t hits, const std::optional<std::string>& error);
	SearchOutcome answered(const Pending& pending, const thinking::Reply& result);
	void advance_searches();
	int advance_tags();

	org::Store& store_;
	ServicePorts ports_;
	std::mutex advance_mutex_;	//advance を重ねない
	std::deque<CorpusDoc> tagging_;	//advance_mutex_ の中で触る
	bool tagging_paused_ = false;	//AI が使えないことを知らせ済み。advance_mutex_ の中で触る
	std::mutex pending_mutex_;
	std::deque<Pending> pending_;	//受け付けた順
};

} // namespace concordia::knowledge_search
