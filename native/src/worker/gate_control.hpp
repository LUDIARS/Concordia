// Domain: execution-worker
// 管制への公開の道 (spec/feature/worker-gate.md 第 6 章): 外向きの WSS 443。切れている間だけ、要求 1 つずつの HTTPS に替える。
//  - 要求にも答えにも署名が付く。署名の合わない答え (間の入り口のエラーなど) は、届いたか分からないと数える
//  - 溜めて待つ問い合わせはしない。仕事の有無は、動きがあれば 5 秒、無ければ 30 秒おき。失敗は倍々で 60 秒まで。前後 10% ずらす
//  - 間を置いている間の同じ問い合わせには、直前の答えを返す。変わっていなければ、管制は中身を送らない
//  - 送り直しはしない。例外は、管制が何もしていないと署名付きで言った時 (起動の印が替わった・時計が違う) の 1 回だけ
// Thread-safety: thread-safe。答えが来るまで待つので、I/O の糸からは呼ばない
#pragma once
#include "worker/control.hpp"
#include "worker/gate_socket.hpp"
#include "worker/identity.hpp"

#include <lapilli/json.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace concordia::worker {

class GateControl final : public Control {
public:
	struct Options {
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;	//資格も中身も渡さない
		bool use_socket = true;	//試験だけが切る (短い問い合わせの道だけを使う)
	};
	GateControl(Identity identity, Options options);
	~GateControl() override;
	GateControl(const GateControl&) = delete;
	GateControl& operator=(const GateControl&) = delete;

	ControlAnswer launcher(session_runs::LauncherCall call, const std::string& site, const std::string& token, const std::string& body) override;
	ControlAnswer attempt(session_runs::AttemptCall call, const std::string& proof, const std::string& body) override;
	ControlAnswer recover(const std::string& body) override;
	ControlAnswer put(chain::RelayCall call, const std::string& body) override;
	[[nodiscard]] bool connected() const override;
	[[nodiscard]] std::string route() const override;
	//要求 1 つずつの道で名乗ってみる。通れば空、通らなければ人が読む理由 (初めの設定と復旧で使う)
	std::string probe();

private:
	//1 度送った結果
	struct Said {
		enum class Kind { NotSent, NoAnswer, Refused, Answered } kind = Kind::NotSent;
		int status = 0;	//Answered は台帳の答え、NoAnswer は署名の無い答えの HTTP の番号 (答えが無ければ 0)
		std::string body;
		std::string refused;
	};
	//仕事の有無の問い合わせ 1 つ (拠点とトークンごと)
	struct Poll {
		std::string body;
		std::string tag;
		bool good = false;	//直前の問い合わせに答えが来た
		int failures = 0;
		std::int64_t next_at = 0;
	};

	//起動の印と時計を合わせる
	Said meet();
	Said ask(const std::string& call, const lapilli::Json& params, const std::string& known = {});
	Said ask_once(const std::string& call, const lapilli::Json& params, const std::string& known, bool may_use_socket);
	std::string framed(const std::string& call, const lapilli::Json& params, const std::string& known, const std::string& id) const;
	Said post(const std::string& id, const std::string& frame);
	std::optional<Said> over_socket(const std::string& id, const std::string& frame);
	//署名と相手と番号を確かめて読む。合わなければ nullopt
	std::optional<Said> read_answer(std::string_view text, std::string_view id);
	ControlAnswer reserved(const lapilli::Json& params);
	ControlAnswer told(const Said& said);
	void hold(std::int64_t for_ms);
	void lose_all();
	void keep_open(const std::stop_token& stop);
	void say(const std::string& line);

	Identity identity_;
	Options options_;
	std::atomic<bool> stopping_{false};
	mutable std::mutex mutex_;
	std::condition_variable_any changed_;
	std::string epoch_;	//管制の起動の印。初めは知らない
	std::int64_t offset_ms_ = 0;	//管制の時計 - 自分の時計
	std::int64_t held_until_ = 0;	//これより前には何も送らない (Retry-After)
	std::int64_t busy_until_ = 0;	//仕事が動いているとみなす間
	std::int64_t answered_at_ = 0;
	std::string last_said_;	//同じ記録を続けて書かない
	std::map<std::string, std::promise<std::string>, std::less<>> waiting_;
	std::map<std::string, Poll, std::less<>> polls_;
	std::shared_ptr<GateSocket> socket_;
	std::jthread keeper_;	//最後に作り、最初に止める
};

} // namespace concordia::worker
