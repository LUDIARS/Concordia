// Domain: nexus-intake
// 動いているセッションとの会話の中継 (計画の決定 83、spec/feature/nexus-cc-intake.md 第 9 章)。
// 正本は Nexus。ここは本文をメモリにだけ、見る人がいる間だけ持つ (DB・記録・例外の文には出さない)。
//   - 読む要求が来たら chat-watch を出し、30 秒読まれなければ chat-unwatch を出して文を捨てる
//   - 10 秒答えが無ければ unsupported。つながり直したら chat-watch を送り直し、id と rev で重なりを除く
//   - 文の数と量・同時に見る走行の数に上限がある。超えたら古い文から捨て、truncated を立てる
//   - 送った物の結果は session_chat_requests が覚える
// 誰に見せてよいか (拠点の持ち主か) は呼ぶ側 (http/session_chat_routes) が先に確かめる。
// 時刻は渡された時計だけを見る (進み続ける時計を渡す)。
// Thread-safety: どの糸から呼んでもよい。送るときは鍵を放し、出す順だけを守る。
#pragma once
#include "federation/protocol.hpp"
#include "nexus/session_chat_log.hpp"
#include "nexus/session_chat_requests.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace concordia::nexus {

struct SessionChatLimits {
	std::int64_t idle_ms = 90'000;	//読まれなくなってから捨てるまで。30 秒ごとに読む画面 (/ui) が、1 回抜けても続く長さ
	std::int64_t watch_answer_ms = 10'000;	//chat-watch の答えを待つ長さ
	int snapshot_messages = 100;	//chat-watch の limit
	std::size_t messages_per_run = 400;
	std::size_t bytes_per_run = 4u << 20;
	std::size_t bytes_total = 64u << 20;
	std::size_t watches_per_user = 8;
	std::size_t watches_total = 64;
	ChatRequestLimits requests;
};

struct SessionChatDeps {
	//拠点へ出す。つながっていなければ false。待たせない
	std::function<bool(const std::string& site_id, const federation::Frame& frame)> send;
	std::function<std::int64_t()> now_ms;	//進み続ける時計
	std::function<std::string()> new_id;
	std::function<void(const std::string& message)> log;	//拠点の ID と種類だけを書く
	//開いてもらった会話の答え (run_id が無ければ開けなかった) と、会話の終わり。Cc の AI との会話の資格が使う
	std::function<void(const std::string& site_id, const std::string& request_id, const std::optional<std::string>& run_id)> opened{};
	std::function<void(const std::string& site_id, const std::string& run_id)> closed{};
};

struct SessionChatReading {
	enum class Outcome { Ok, SiteOffline, TooMany };
	Outcome outcome = Outcome::Ok;
	std::string status;	//connecting / live / unsupported / closed
	std::optional<std::string> closed_reason;
	std::optional<std::string> state;
	bool truncated = false;	//これより前か、間の文がある
	ChatLog::Reading log;
};

struct SessionChatSubmission {
	enum class Outcome { Sent, Known, Reused, SessionEnded, SiteOffline, TooMany };
	Outcome outcome = Outcome::Sent;
	std::optional<ChatRequest> request;	//Sent と Known のとき
};

class SessionChatRelay {
public:
	SessionChatRelay(SessionChatDeps deps, SessionChatLimits limits);

	//--- 拠点の側 (連合の口の糸) ---
	//つながった。前の接続が残っていれば、切れた物として扱ってから見直す
	void site_connected(const std::string& site_id);
	void site_disconnected(const std::string& site_id);
	//Nexus → Cc の 5 種。ほかのフレームは無視する
	void receive(const std::string& site_id, const federation::Frame& frame);
	//拠点が失効した。持っている会話も捨てる
	void forget_site(const std::string& site_id);

	//--- 画面の側 ---
	[[nodiscard]] bool connected(const std::string& site_id) const;
	[[nodiscard]] bool watching(const std::string& site_id, const std::string& run_id) const;
	//今見ていて、Nexus から届いている走行の様子。様子の語が届いていなければ空の文字。見ていなければ nullopt
	[[nodiscard]] std::optional<std::string> live_state(const std::string& site_id, const std::string& run_id) const;
	//文を読む。見ていなければ見始める。閉じた走行と切れている拠点からは、見始めない
	SessionChatReading read(const std::string& site_id, const std::string& run_id, const std::string& user_id, const std::optional<std::string>& after);
	//ChatSendFrame / ChatReplyFrame / ChatControlFrame / ChatOpenFrame を 1 度だけ出す。ended は、呼ぶ側が走行の終わりを知っているとき
	SessionChatSubmission submit(const std::string& site_id, const federation::Frame& frame, bool ended);
	[[nodiscard]] std::optional<ChatRequest> request(const std::string& user_id, const std::string& request_id);

	//期限を見る (1 秒ほどの刻みで呼ぶ)
	void tick();

private:
	enum class Status { Connecting, Live, Unsupported, Closed };
	struct Watch {
		std::string user_id;
		Status status = Status::Connecting;
		std::optional<std::string> closed_reason;
		std::optional<std::string> state;
		bool truncated = false;
		bool awaiting = true;	//chat-watch を出してから、まだ何も届いていない
		bool skip_logged = false;
		std::int64_t asked_at_ms = 0;
		std::int64_t read_at_ms = 0;
		ChatLog log;
	};
	using RunKey = std::pair<std::string, std::string>;	//拠点と走行
	struct Outgoing {
		std::string site_id;
		federation::Frame frame;
		std::optional<std::pair<std::string, std::string>> request;	//利用者と request_id
	};

	//以下は mutex_ を持って呼ぶ
	void expire(std::int64_t now_ms);
	void ask(const RunKey& key, Watch& watch, std::int64_t now_ms);
	void drop_connection(const std::string& site_id);
	void store(const std::string& site_id, Watch& watch, std::vector<federation::ChatMessage> messages, std::size_t skipped, const std::optional<std::string>& state);
	void trim(Watch& watch);
	static SessionChatReading reading_of(const Watch& watch, const std::optional<std::string>& after);

	//mutex_ を持たずに呼ぶ。出す物を順に送る (先に送っている糸がいれば、その糸に任せる)
	void flush();

	const SessionChatDeps deps_;
	const SessionChatLimits limits_;
	mutable std::mutex mutex_;
	std::set<std::string> connected_;
	std::map<RunKey, Watch> watches_;
	ChatRequestBook requests_;
	std::deque<Outgoing> outbox_;
	bool sending_ = false;
};

} // namespace concordia::nexus
