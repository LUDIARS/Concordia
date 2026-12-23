// つないだ後の進行 (TS 版 application/{hub-session,connection-registry,geo-guard,melpomene-http}.ts、計画の決定 67)。
//   1. 場所の判定 (Cloudflare を通らない外からの接続は断る)
//   2. Authorization の Bearer、無ければ 5 秒以内の auth フレームで本人を確かめる
//   3. 許可国の外なら記録して知らせ、方針が block なら切る。1 トークン 2 本まで
//   4. 要求ごとに: トークンの見直し → 毎分 60 件 → 投稿は毎分 10 件 → 実行
// 通信路は知らない。送受信は Socket だけを通す (server.hpp が渡す)。
// Thread-safety: thread-safe。認証が済むまでの start と receive は 1 つずつ順に呼ぶ
#pragma once
#include "unity_hub/limits.hpp"
#include "unity_hub/methods.hpp"
#include "unity_hub/origin_policy.hpp"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace concordia::unity_hub {

class Session;

class Registry {
public:
	//1 トークンの本数に余りがあれば登録して true
	bool add(const std::shared_ptr<Session>& session, const Token& token);
	void remove(const Session* session);
	[[nodiscard]] std::size_t size() const;
	void close_tokens(const std::vector<std::string>& token_ids, const std::string& reason);
	void close_user(const std::string& user_id);
	void close_all(int code, const std::string& reason);
	//購読している人へ配る。配る直前に、まだ読めるかを確かめる
	void deliver(const std::string& channel_id, const Json& message, const Methods& methods);
	//投稿は 1 人ごとに、接続をまたいで数える
	MinuteLimiter posts{kPostsPerMinute};

private:
	struct Entry {
		std::shared_ptr<Session> session;
		std::string token_id;
		std::string user_id;
	};
	[[nodiscard]] std::vector<Entry> entries() const;
	mutable std::mutex mutex_;
	std::map<const Session*, Entry> entries_;
};

class GeoGuard {
public:
	struct Deps {
		std::vector<std::string> allowed_countries;
		GeoPolicy policy = GeoPolicy::block;
		HubStore* store = nullptr;
		GuildPort* guild = nullptr;
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> warn;
	};
	explicit GeoGuard(Deps deps) : deps_(std::move(deps)) {}

	//channel は "ws" か "http"。Cloudflare を通っていなければ記録する
	GeoVerdict admit(const Origin& origin, const std::string& channel);
	//本人が分かった後の判定。通してよければ true
	bool allow(const GeoVerdict& verdict, const Token& token, const std::string& channel);

private:
	Deps deps_;
	Throttle notices_{kHourMs};	//同じトークンの同じ国は 1 時間に 1 回だけ知らせる
};

//口と全部の接続が共有する部品
struct SessionDeps {
	const Authenticator* authenticator = nullptr;
	GeoGuard* geo = nullptr;
	Registry* registry = nullptr;
	const Methods* methods = nullptr;
	HubStore* store = nullptr;
	std::function<std::int64_t()> now_ms;
};

class Session : public std::enable_shared_from_this<Session> {
public:
	struct Socket {
		//どちらも待たずに戻る。呼んだ順に送る
		std::function<void(std::string text)> send;
		std::function<void(int code, const std::string& reason)> close;
	};
	Session(const SessionDeps& deps, Socket socket, Origin origin, std::optional<std::string> authorization)
		: deps_(deps), socket_(std::move(socket)), origin_(std::move(origin)), authorization_(std::move(authorization)) {}

	void start();
	void auth_timed_out();	//つないで kAuthTimeout たった
	void receive(const std::string& text, bool binary);
	void closed();	//通信路が閉じた
	[[nodiscard]] bool is_open() const;	//認証が済んでいるか

	//Registry から
	void terminate(int code, const std::string& reason);
	[[nodiscard]] bool subscribed(const std::string& channel_id) const;
	void push_event(const std::string& event, const Json& data);

private:
	enum class State { awaiting_auth, authenticating, open, closed };
	void authenticate(const std::string& plain, const std::optional<std::string>& frame_id);
	void run(const Frame& frame);
	void record_auth(const std::optional<Token>& token, const std::string& result) const;
	bool move_to(State from, State to);	//今が from のときだけ
	void send(std::string text);	//閉じていなければ送る

	const SessionDeps& deps_;
	Socket socket_;
	const Origin origin_;
	const std::optional<std::string> authorization_;
	GeoVerdict verdict_;	//start だけが書く
	std::optional<Identity> identity_;	//authenticate だけが書き、open になってから読む
	MinuteLimiter requests_{kRequestsPerMinute};
	mutable std::mutex mutex_;
	State state_ = State::awaiting_auth;
	std::set<std::string> subscriptions_;
};

struct HttpAnswer {
	int status = 200;
	Json body;
};
HttpAnswer http_error(ErrorCode code, const std::string& message);

//POST /v1/glab-unity/melpomene/reports。トークンの照合・場所・数の決まりは WebSocket と同じ
class ReportEndpoint {
public:
	explicit ReportEndpoint(const SessionDeps& deps) : deps_(deps) {}
	HttpAnswer handle(const Origin& origin, const std::optional<std::string>& authorization, const std::string& body);

private:
	HttpAnswer refuse(const std::optional<Token>& token, const HubError& error) const;	//記録して断る
	const SessionDeps& deps_;
	MinuteLimiter requests_{kRequestsPerMinute};
};

} // namespace concordia::unity_hub
