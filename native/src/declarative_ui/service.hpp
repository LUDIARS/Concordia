// Domain: declarative-ui
// @spec 宣言的UI の画面 / 4. 画面の口
// Cc 自身の画面の 4 つの頼み (connect・sync・act・close)。言葉と形は個人の画面の契約 cc-front/1 と同じで、人の操作 (human) も行える所だけが違う。
// 許すかどうかは決めない。来た人の見え方のまま今ある口 (/v1/…) へ渡し、断るかどうかは元の口が決める。
//   確かめる順: 人か (道具の鍵と AI を断る) → 同じオリジンの画面から来たか → 接続 → 回数 → 操作の一覧 → 入力の形
// Thread-safety: thread-safe
#pragma once
#include "custom_frontend/reader.hpp"
#include "http/access.hpp"
#include "http/slow_lane.hpp"
#include "interfaces/catalog.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>

namespace concordia::declarative_ui {

using custom_frontend::Answer;
using custom_frontend::Dispatch;
using lapilli::Json;

class Service {
public:
	struct Options {
		Dispatch dispatch;	//今ある口
		std::function<http::SlowLane*(const lapilli::http::ServerRequest&)> lane;	//順に動かす操作 (確認) の列。無ければその場で動かす
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
	};
	explicit Service(Options options) : options_(std::move(options)) {}

	//verb は connect・sync・act・close のどれか
	Answer handle(const std::string& verb, const lapilli::http::ServerRequest& request, const http::RequestContext& context);

private:
	struct Connection {
		std::string who;
		std::int64_t seen_at = 0;
		double left = custom_frontend::kBurst;
		std::int64_t filled_at = 0;
	};
	//行った操作の控え。メモリだけに持つ
	struct Act {
		enum class State { running, done, unknown };
		State state = State::running;
		std::string what;	//操作と入力の要約値
		Answer answer;
		std::int64_t at = 0;
	};
	struct Seat {	//来た要求と、その人の見え方
		const lapilli::http::ServerRequest& request;
		const http::RequestContext& context;
		std::string who;
	};
	Answer connect(const Seat& seat, const Json& ask);
	Answer sync(const Seat& seat, const Json& ask);
	Answer act(const Seat& seat, const Json& ask);
	Answer close(const Seat& seat, const Json& ask);
	std::optional<Answer> enter(const Seat& seat, const Json& ask);
	Answer call(const Seat& seat, const interfaces::Operation& operation, const Json& input);
	void tidy(std::int64_t now);

	Options options_;
	std::mutex mutex_;	//下の 2 つ
	std::map<std::string, Connection> connections_;	//合言葉 → 接続
	std::map<std::string, Act> acts_;	//"人\nrequestId" → 控え
};

} // namespace concordia::declarative_ui
