// Domain: custom-frontend
// @spec カスタマイズドフロントエンド / 5. API と通信
// 個人の画面の代わりに、今ある口 (/v1/…) を読み書きする所。
//   - 読んだ物は、本人ごとに短い間だけメモリに持つ。画面を何枚開いても、元の口へは 1 回しか行かない
//   - 口には、クライアントの鍵で来た要求と同じ見え方で渡す。管理者の印・管理トークン・同じ機械の信用は渡さない
// Thread-safety: thread-safe。同じ物を同時に頼まれたら、1 人が読み、ほかは待つ
#pragma once
#include "custom_frontend/book.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace concordia::custom_frontend {

//今ある口 (http::Routes::handle)
using Dispatch = std::function<lapilli::http::ServerResponse(const lapilli::http::ServerRequest&, const http::RequestContext&)>;

//ワークフローの定義を扱う口 (/v1/ana/workflows)。運営エンジンを動かしていなければ空。役割の確かめは、向こうがする
struct WorkflowPort {
	std::function<Answer(const std::string& user, const std::string& uid, const std::string& project)> read;	//uid が空なら一覧、"parts" なら部品
	std::function<Answer(const std::string& user, const Json& draft)> check;
	std::function<Answer(const std::string& user, const Json& draft)> save;
};

struct Seen {
	Answer answer;
	std::string mark;	//中身の印。同じなら変わっていない
	std::int64_t at = 0;	//元を読んだ時刻
};

class Reader {
public:
	Reader(Dispatch dispatch, WorkflowPort workflows, std::function<std::int64_t()> now_ms) : dispatch_(std::move(dispatch)), workflows_(std::move(workflows)), now_ms_(std::move(now_ms)) {}

	//input は検査を通った物
	Seen read(const App& app, const std::string& user, const FrontOperation& operation, const Json& input);
	//行われたか分からない時は throw する
	Answer write(const App& app, const std::string& user, const FrontOperation& operation, const Json& input);
	//書いた人の写しを捨てる。次は元から読む
	void forget(const std::string& user);
	const WorkflowPort& workflows() const { return workflows_; }

private:
	struct Entry {
		std::mutex mutex;
		bool filled = false;
		Seen seen;
		//下の 3 つは Reader::mutex_ で守る
		std::int64_t touched_at = 0;
		std::int64_t fresh_until = 0;	//0 なら、まだ読んでいる
		std::size_t bytes = 0;
	};
	Answer fetch(const App& app, const std::string& user, const FrontOperation& operation, const Json& input) const;
	Answer ask(const App& app, const std::string& user, const FrontOperation& operation, const Json& input) const;

	void tidy(std::int64_t now);

	Dispatch dispatch_;
	WorkflowPort workflows_;
	std::function<std::int64_t()> now_ms_;
	std::mutex mutex_;
	std::map<std::string, std::shared_ptr<Entry>> entries_;	//"利用者\n操作\n入力"
};

} // namespace concordia::custom_frontend
