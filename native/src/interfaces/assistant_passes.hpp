// Domain: http-interface
// Cc の AI との会話 (spec/feature/cc-assistant-chat.md) に使う Nexus のセッションへ渡す、短い資格。
//   - 1 つの会話に 1 つ。話している本人の見える範囲と、操作の一覧の AI に渡してよい物だけに効く (http/interface_routes の pass_assistant)
//   - 本人が会話を開いている間だけ生きる: 最後に本人が読むか書くかしてから 1 時間で効かなくなり、また開けば効く。会話が終われば消える
//   - メモリだけに持つ。平文は chat-open のフレームに 1 度だけ載せ、ここにはハッシュだけを残す。Cc が起動し直せば全部効かなくなる
// Thread-safety: どの糸から呼んでもよい。
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::interfaces {

//話している本人から引き継ぐ見える範囲。管理者の印・管理トークン・SSO の名乗りは引き継がない
struct AssistantScope {
	std::string user_id;
	bool public_side = false;
	bool reads_pages = false;	//本人が、管理者か手元の loopback だけに見せる口を読めるか
};

//本人が開いた会話
struct OpenedChat {
	std::string site_id;
	std::string run_id;
	std::int64_t age_ms = 0;	//開いてからの長さ
	bool doubted = false;	//拠点がつながり直してから、会話が続いていると分かっていない
};

class AssistantPasses {
public:
	static constexpr std::int64_t kLifeMs = 60 * 60'000;
	static constexpr std::int64_t kKeepMs = 24 * 60 * 60'000;	//効かなくなっても、開いた会話だと覚えておく長さ
	static constexpr std::size_t kPerUser = 8;
	static constexpr std::size_t kTotal = 64;

	explicit AssistantPasses(std::function<std::int64_t()> now_ms) : now_ms_(std::move(now_ms)) {}	//進み続ける時計

	//平文を返す。1 人の数か全体の数がいっぱいなら nullopt
	std::optional<std::string> issue(const std::string& site_id, const std::string& request_id, const AssistantScope& scope);
	//頼んだ会話の答え。run_id が無ければ開けなかったので消す
	void settle(const std::string& site_id, const std::string& request_id, const std::optional<std::string>& run_id);
	void revoke(const std::string& token);
	void close(const std::string& site_id, const std::string& run_id);
	void forget_site(const std::string& site_id);
	//本人が会話を開いている。見える範囲も今の物に直す
	void renew(const std::string& site_id, const std::string& run_id, const AssistantScope& scope);

	std::optional<AssistantScope> find(const std::string& token);
	//この会話を開いた人。Cc の AI との会話でなければ nullopt
	std::optional<std::string> opener(const std::string& site_id, const std::string& run_id);
	//その人が開いた会話 (拠点と走行の順)
	std::vector<OpenedChat> opened_by(const std::string& user_id);
	//拠点がつながり直した。Nexus が起動し直していれば会話は消えているので、確かめるまで疑う
	void doubt_site(const std::string& site_id);
	//会話が続いていると分かった
	void confirm(const std::string& site_id, const std::string& run_id);

private:
	struct Pass {
		std::string site_id;
		std::string request_id;
		std::optional<std::string> run_id;
		AssistantScope scope;
		std::int64_t used_at_ms = 0;
		std::int64_t opened_at_ms = 0;
		bool doubted = false;
	};
	void sweep(std::int64_t now);	//mutex_ を持って呼ぶ

	const std::function<std::int64_t()> now_ms_;
	std::mutex mutex_;
	std::map<std::string, Pass> passes_;	//平文の SHA-256 → 資格
};

} // namespace concordia::interfaces
