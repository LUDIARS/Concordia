// Domain: custom-frontend
// @spec カスタマイズドフロントエンド / 4. つなぐ前の確かめと、管理者の画面・5. API と通信
// 個人の画面の 4 つの頼み (connect・sync・act・close) の判断。HTTP と MCP のどちらから来ても、ここを通る。
//   確かめる順: 契約の版 → 登録と承認 → 使ってよい人 → 来た道 (Artifact か site か、site なら発信元) → 接続 → 回数 → 許可 → 入力の形
// Thread-safety: thread-safe
#pragma once
#include "custom_frontend/book.hpp"
#include "custom_frontend/reader.hpp"

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>

namespace concordia::custom_frontend {

//要求を運んできた道。origin は site のとき、ブラウザが付けた発信元
struct Caller {
	Pass pass;
	std::string origin;
};

//知らせを続けて受ける接続が、何を見ているか
struct Watch {
	App app;
	Connection connection;
	struct Item {
		std::string key;
		const FrontOperation* operation = nullptr;
		Json input;
		std::string mark;	//最後に送った中身の印。まだなら空
	};
	std::vector<Item> items;
	std::size_t next = 0;	//次に見始める所
};

class Service {
public:
	struct Options {
		std::string screens_url;	//Cc の基本の画面 (https://公開ホスト)。画面がリンクを作るのに使う
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
	};
	Service(Options options, Book& book, Reader& reader) : options_(std::move(options)), book_(book), reader_(reader) {}

	static Json meta();
	Answer connect(const Caller& caller, const Json& ask);
	Answer sync(const Caller& caller, const Json& ask);
	Answer act(const Caller& caller, const Json& ask);
	Answer close(const Caller& caller, const Json& ask);

	//知らせの始め。sync と同じ本文。できなければ断りの答え
	std::expected<Watch, Answer> watch(const Caller& caller, const Json& ask);
	//変わった物だけ。何も変わっていなければ空の配列。見ている印も進める。1 回に送る大きさを超える分は、次の回に続きから返す
	Json changes(Watch& watch);

private:
	struct Found {
		App app;
		Connection connection;
	};
	std::expected<Found, Answer> enter(const Caller& caller, const Json& ask, double cost);
	static std::expected<std::vector<Watch::Item>, Answer> items_of(const App& app, const Json& ask);
	Seen own_drafts(const Found& who);
	Json result(const Found& who, Watch::Item& item);
	std::int64_t throttled(const std::string& connection, double cost);
	Answer perform(const Found& who, const FrontOperation& operation, const Json& input);

	struct Bucket {
		double left = kBurst;
		std::int64_t filled_at = 0;
	};
	Options options_;
	Book& book_;
	Reader& reader_;
	std::mutex mutex_;	//下の 2 つ
	std::map<std::string, Bucket> buckets_;
	std::set<std::string> acting_;	//いま行っている操作 ("利用者\n画面\nrequestId")
};

} // namespace concordia::custom_frontend
