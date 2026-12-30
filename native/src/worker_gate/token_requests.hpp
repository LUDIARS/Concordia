// Domain: worker-gate
// 端末 (concordia-cli worker-token) から頼み、Cernere でログインした管理者が画面で許す、トークンの頼みの控え。
//  - 端末には合言葉 (人が画面に打つ) と受け取りの鍵 (端末だけが持つ) を返す。どちらか片方では何も起きない
//  - 許すまで何も変えない。10 分で消える。控えはメモリだけで、再起動すると消える
// Thread-safety: thread-safe
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::worker_gate {

inline constexpr std::int64_t kTokenRequestMs = 10LL * 60 * 1000;

class TokenRequests {
public:
	explicit TokenRequests(std::function<std::int64_t()> now_ms) : now_ms_(std::move(now_ms)) {}

	struct Opened {
		std::string code;	//人が画面に打つ
		std::string key;	//秘匿値。端末が結果を受け取る時に出す
		std::int64_t expires_at = 0;
	};
	//多すぎれば nullopt。ask は許す人に見せる中身
	std::optional<Opened> open(lapilli::Json ask);
	std::optional<lapilli::Json> ask_of(const std::string& code);
	//許すか断るか。どちらも 1 度だけ。run は許した時の仕事で、その答えを端末に渡す。無い・済んだ合言葉なら false
	bool decide(const std::string& code, const std::function<lapilli::Json(const lapilli::Json& ask)>& run);
	//端末が受け取る。待っている間は {"state":"waiting"}。渡したら消す。無ければ nullopt
	std::optional<lapilli::Json> collect(const std::string& key);

private:
	struct Entry {
		std::string key_hash;
		lapilli::Json ask;
		lapilli::Json result;	//決まるまで null
		std::int64_t expires_at = 0;
	};
	void sweep();

	std::function<std::int64_t()> now_ms_;
	std::mutex mutex_;
	std::map<std::string, Entry, std::less<>> entries_;	//合言葉ごと
};

} // namespace concordia::worker_gate
