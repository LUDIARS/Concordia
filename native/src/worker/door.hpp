// Domain: execution-worker
// ワーカーの、同じ PC の中だけの口。Unix ソケット (権限 0600、同じ利用者だけ) か、Windows の名前付きパイプ (ほかの PC からは断る)。
// Web の待受 (TCP の port) は開かない。1 回の接続で、1 行の JSON を受けて 1 行の JSON を返す。
#pragma once
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace concordia::worker {

class DoorError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//Thread-safety: 1 本の糸から使う
class Stream {
public:
	virtual ~Stream() = default;
	//届いた分。相手が閉じた・時間切れ・待受が止まったなら空
	virtual std::optional<std::string> read_some(std::chrono::milliseconds within) = 0;
	virtual bool write_all(std::string_view data, std::chrono::milliseconds within) = 0;
};

//Thread-safety: accept は何本の糸から呼んでもよい。stop は、待っている糸を全部起こす
class Listener {
public:
	virtual ~Listener() = default;
	//止まったら空
	virtual std::unique_ptr<Stream> accept() = 0;
	virtual void stop() = 0;
};

//場所の形が違えば理由。空ならよい
std::string endpoint_problem(const std::string& endpoint);
//開けない・もう使われているなら DoorError
std::unique_ptr<Listener> listen(const std::string& endpoint);
//つなげなければ空
std::unique_ptr<Stream> connect(const std::string& endpoint);

//1 行読む。大きすぎる・来ないなら空
std::optional<std::string> read_line(Stream& stream, std::size_t max, std::chrono::milliseconds within);
//stop されるまで、threads 本の糸で答える
void serve(Listener& listener, int threads, const std::function<std::string(const std::string& line)>& answer);

} // namespace concordia::worker
