// Domain: org-key-budget
// @spec 組織キー予算 — 組織名義の API キーの使用量を人ごとに配分する / 6. 判定の場所と順番 / 6.2 API を呼ぶたび (予約と精算)
// Cc 自身が AI を呼ぶ、ただ 1 つの口 (計画の決定 71)。
//   - 使う鍵は組織名義の API キーだけ (CONCORDIA_ANTHROPIC_API_KEY)。個人契約の CLI ログインは使わない。
//   - 呼ぶたびに予算を予約し、応答の usage で精算する。鍵が無い・予算が足りない・単価の無いモデルのときは呼ばずに理由を返す。
//   - Cc の側の道具 (Request::tools) を渡すと、モデルが道具を呼ぶ間は結果を返して続ける。予算は 1 回の要求ごとに通す。
//   - 送り直しはしない (同じ依頼を 2 度払わないため)。もう一度試すかは呼ぶ側が決める。
//   - 鍵と依頼の本文は、ログにも結果にも出さない。
// Thread-safety: thread-safe。call は応答まで待つので、受付の糸からは呼ばない。
#pragma once
#include "ai/budget.hpp"
#include "ai/messages.hpp"

#include <lapilli/http/client.hpp>

#include <atomic>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ai {

enum class Outcome {
	Answered,
	NoKey,	//使えない: 組織の API キーが無い、または CONCORDIA_AI が切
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
	//人に見せる文。金額と上限の値は入れない
	[[nodiscard]] std::string notice() const;
};

//役割からモデルの ID。環境の CONCORDIA_AI_MODEL_<役割> が既定より優先
std::map<std::string, std::string> default_models();

class Caller {
public:
	using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
	struct Deps {
		bool enabled = true;
		std::optional<std::string> api_key;
		std::map<std::string, std::string> models = default_models();
		Fetch fetch;	//テストは偽の応答に替える
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
	};
	//budget は無くてもよい (そのときは呼ばない)
	Caller(BudgetStore* budget, Deps deps) : budget_(budget), deps_(std::move(deps)) {}

	Reply call(const Request& request);
	//動かせるか。動かせなければ理由 (disabled・no_key・budget_unavailable)
	[[nodiscard]] std::optional<std::string> unavailable() const;
	//今は呼んでも予算を通らないと分かっているか、動かせないときの返事。呼べそうなら nullopt。何も記録しない
	[[nodiscard]] std::optional<Reply> blocked() const;
	void stop() { stopping_ = true; }

private:
	//道具の呼び出しを動かして、結果の発言を作る。asked は頼まれた数。止めるときは nullopt にして理由を stopped に置く
	std::optional<Json> run_tools(const Request& request, const std::vector<ToolCall>& calls, std::int64_t deadline, int& asked, std::string& stopped) const;
	BudgetStore* budget_;
	Deps deps_;
	std::atomic<bool> stopping_{false};
};

} // namespace concordia::ai
