// Domain: delegated-thinking
// 「考える仕事」を頼み、答えを後で受ける口。機能はこの口だけを知り、だれがどこで考えるかは知らない。
//   - 頼む側は待たない。同じ Work (feature と key が同じ物) を何度でも ask し、答えがそろうまでは nullopt、そろえば 1 度だけ答えを受け取る
//   - key は仕事の中身から決まる名前にする。同じ key で頼み直しても、仕事は 1 つのまま (二重に払わない)。やり直すときは key を変える
//   - 答えの中身 (引用・形・許可) を確かめるのは頼んだ側
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace concordia::thinking {

using lapilli::json::Json;

struct Image {
	std::string media_type;	//image/png など
	std::string base64;
};

//Web 取得で実際に読んだ本文。引用はモデルの書き写しではなく、ここから確かめる
struct FetchedPage {
	std::string url;
	std::string title;
	std::string text;
};

struct Work {
	std::string feature;	//台帳に残す名前 (discussion など)
	std::string key;	//feature の中で 1 つに決まる名前
	std::string role = "sonnet";	//opus・sonnet・haiku・fable
	std::string prompt;
	std::vector<Image> images;
	std::optional<Json> schema;	//あれば、この形の JSON で答えさせる
	std::string effort = "medium";
	int max_tokens = 16'000;
	int timeout_ms = 120'000;	//始めてからの上限
	std::optional<std::int64_t> wait_ms;	//始まるのを待つ長さ。過ぎたら頼まなかったことにする (reason は expired)。無ければ決めない
	int web_search_uses = 0;
	int web_fetch_uses = 0;
	int web_fetch_max_tokens = 20'000;
};

//環境の PC にしか無い物 (作業コピーの git の記録など) を読む仕事。AI は使わない。答えは Reply::json
struct ReadWork {
	std::string feature;
	std::string key;	//Work と同じく、同じ名前なら 1 つの仕事
	std::string kind;	//何を読むか (git-log など)。環境は、読んでよいと決めた種類だけを受ける
	Json params = Json::object();	//命令ではなく、何が欲しいかだけを書く。読み方は環境が決める
	int timeout_ms = 60'000;
	std::optional<std::int64_t> wait_ms;
};

enum class Outcome {
	Answered,
	Unavailable,	//使えない。reason は disabled (委託が切)・closed (受けるワーカーが無い)・委託先が付けた符号
	BudgetRefused,	//予算で止めた。reason は予約の理由
	ModelRefused,	//安全上の拒否
	Failed,	//通信・応答の誤り
};

struct Reply {
	Outcome outcome = Outcome::Failed;
	std::string text;
	std::optional<Json> json;	//schema を渡したとき
	std::vector<FetchedPage> pages;
	std::string model;
	std::string reason;	//符号 (stopped・http_429・empty_answer・tool_limit・cancelled など)
	[[nodiscard]] bool ok() const { return outcome == Outcome::Answered; }
	//委託する仕事を受ける環境が、まだ無い。つながれば動く
	[[nodiscard]] bool closed() const { return outcome == Outcome::Unavailable && reason == "closed"; }
	//人が設定か上限を直すまで、頼み直しても動かない
	[[nodiscard]] bool blocked() const { return outcome == Outcome::Unavailable || outcome == Outcome::BudgetRefused; }
	//人に見せる文。金額と上限の値は入れない
	[[nodiscard]] std::string notice() const;
};

//Thread-safety: 実装は thread-safe にする。ask は考え終わるのを待たない
class Desk {
public:
	virtual ~Desk() = default;
	//頼めるか。頼めなければ理由 (disabled・budget_unavailable・closed)
	[[nodiscard]] virtual std::optional<std::string> unavailable() const = 0;
	//まだなら nullopt。頼めないと分かっているときは、その理由の Reply をすぐ返す
	virtual std::optional<Reply> ask(const Work& work) = 0;
	//環境に委託する口か。委託なら、答えまで何時間も待つことがあり、管制が上げ直しても仕事は続く。機能は、待っていることを人に見せる
	[[nodiscard]] virtual bool delegated() const { return false; }
	//読む仕事を頼む。ask と同じ形で、委託でない口は受けない (closed)
	virtual std::optional<Reply> read(const ReadWork& work);
	//答えが要らなくなった仕事をやめる。もう始まっていても、答えは受け取らない。無い仕事なら何もしない
	virtual void cancel(const std::string& /*feature*/, const std::string& /*key*/) {}
	//待っている理由を人に見せる文。待っていない・分からないなら空
	[[nodiscard]] virtual std::string waiting_notice(const std::string& /*feature*/, const std::string& /*key*/) { return {}; }
};

//委託が切 (CONCORDIA_DELEGATED_THINKING) のときの口。何も頼まず、使えない理由を返す
class OffDesk : public Desk {
public:
	[[nodiscard]] std::optional<std::string> unavailable() const override { return "disabled"; }
	std::optional<Reply> ask(const Work& work) override;
	std::optional<Reply> read(const ReadWork& work) override;
};

//頼めないときに人へ見せる文。頼めるなら空
std::string unavailable_notice(const Desk* desk);

} // namespace concordia::thinking
