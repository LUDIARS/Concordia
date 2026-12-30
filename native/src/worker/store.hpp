// Domain: execution-worker
// ワーカーの控え (spec/feature/execution-worker.md 第 3 章)。残すのは、受けた割当と実行の意図、適用済みの設定の印、管制がまだ受け取っていない結果だけ。
// 台帳の正本は管制にある。鍵・資格・トークン・入力の値は書かない (鍵と乱数はハッシュだけ)。
// 1 つのファイルを使えるワーカーは 1 つ。Thread-safety: thread-safe。書けなければ lapilli::sqlite::Error
#pragma once
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::worker {

struct Assignment {
	std::string attempt_id;
	std::string ledger_epoch;
	std::string site;
	std::string service;
	std::string operation;
	std::string profile;
	std::string target;
	std::string request_hash;
};

//割当の進み具合。後ろへは戻らない
enum class Step {
	Asking,	//起動の許しを聞いている
	Granted,	//許しが出た。起動役に渡してよい
	Unsure,	//聞いた答えを失った。許しが出たか分からないので、二度と起動しない
	Refused,	//許しが出なかった
	Claiming,	//実行権を聞いている。ここから先は、動いたかもしれない
	Claimed,	//実行権が出た
	Ended,	//結果を管制が受け取った
};
std::string_view name_of(Step value);

struct KeptResult {
	std::string attempt_id;
	std::string body;
};

class Store {
public:
	using Now = std::function<std::int64_t()>;
	//前の終わり方で Asking のまま残った物は Unsure にする
	Store(lapilli::sqlite::Database db, Now now_ms);
	static std::unique_ptr<Store> open(const std::string& path, Now now_ms);

	//この控えの持ち主と、使う設定の印。別のワーカーの控えなら false (何も書かない)
	bool adopt(const std::string& worker, const std::string& settings_hash);

	//初めての割当なら Asking で残す。もう知っている物なら false
	bool begin_launch(const Assignment& assignment);
	void set_step(const std::string& attempt_id, Step step);
	//管制に届かなかったと分かった割当を忘れる (また聞いてよい)
	void forget(const std::string& attempt_id);
	//起動口が返した受付の番号を、割当に結び付ける
	void received(const std::string& attempt_id, const std::string& remote_id);
	[[nodiscard]] std::optional<std::string> remote_id(const std::string& attempt_id);
	[[nodiscard]] std::optional<Step> step_of(const std::string& attempt_id);

	//許しの出た割当で、ほかのランナーが聞いていなければ、実行の意図を残して true
	bool begin_claim(const std::string& attempt_id, const std::string& nonce);
	void claimed(const std::string& attempt_id, const std::string& key);
	//その試行の実行権を渡したときの鍵か
	[[nodiscard]] bool holds(const std::string& attempt_id, const std::string& key);
	//その試行の実行権が出た時に、聞いていたランナーの乱数か
	[[nodiscard]] bool claimed_with(const std::string& attempt_id, const std::string& nonce);
	//その割当の起動先。知らない割当なら空
	[[nodiscard]] std::string target_of(const std::string& attempt_id);

	//結果を残す。同じ試行の違う結果がもうあれば false
	bool keep(const std::string& attempt_id, const std::string& body);
	//管制が受け取った。本文を消す
	void delivered(const std::string& attempt_id);
	//管制が受け取らないと答えた。本文は人が見るために残し、もう送らない
	void rejected(const std::string& attempt_id, const std::string& why);
	//まだ届いていない結果。古い順
	[[nodiscard]] std::vector<KeptResult> undelivered();

	struct Counts {
		std::int64_t undelivered = 0;
		std::int64_t rejected = 0;
		std::int64_t unsure = 0;
		std::int64_t running = 0;	//実行の意図を残した後で、終わりを見ていない
	};
	[[nodiscard]] Counts counts();

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	Now now_ms_;
};

} // namespace concordia::worker
