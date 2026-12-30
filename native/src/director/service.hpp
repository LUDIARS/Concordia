// Domain: director-patrol
// Director の案件と工程の記録・状態の遷移・設計 (plan) の承認の記録 (TS 版 src/director/service.ts の写し。計画の決定 71)。
// TS 版との違い: 前例 (Genius) を引かず、判断の依頼はいつも「Genius が利用できない」ときの答えになる。人への質問のカード・セッションへの指示は出さない。
// Thread-safety: thread-safe (org::Store)。changed は書き終えてから、書いた糸で呼ぶ
#pragma once
#include "director/store.hpp"

#include <functional>
#include <stdexcept>

namespace concordia::director {

class NotFound : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};
class InvalidTransition : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

bool can_transition(const std::string& from, const std::string& to);

class Service {
public:
	//changed はカードに見える状態が変わった案件の ID を受ける
	Service(org::Store& store, org::Clock clock, std::function<void(const std::string& case_id)> changed = {}) : store_(store), clock_(std::move(clock)), changed_(std::move(changed)) {}

	//入力は検査済みの本文
	Json create_case(const Json& input);	//{case, steps, decisions}
	std::optional<Json> get_case(const std::string& id);
	Json list_cases(const std::optional<std::string>& team_id, std::int64_t limit);
	Json issue_signals(const std::string& team_id, double days);
	Json append_step(const std::string& case_id, const Json& input);
	//status が無ければ今のまま、note が無ければ変えない (null は消す)
	Json update_step(const std::string& case_id, const std::string& step_id, const std::optional<std::string>& status, const std::optional<Json>& note);
	Json request_decision(const std::string& case_id, const std::string& step_id, const Json& input);	//{decision, step}
	//案件の plan の工程が無ければ nullopt
	std::optional<Json> submit_plan(const std::string& case_id, const Json& input);	//{decision, step}
	std::optional<Json> decide_plan(const std::string& case_id, const Json& input);	//工程

	//見回りの反映。今の状態が進行中のときだけ
	bool settle(const std::string& step_id, const std::string& status, const std::optional<std::string>& note);

private:
	Json step_row(const std::string& case_id, const Json& input, std::int64_t sequence, std::int64_t now) const;
	Json require_step(org::Tx& tx, const std::string& case_id, const std::string& step_id) const;
	Json change(org::Tx& tx, const Json& step, StepChange change) const;	//遷移を確かめて書く
	void notify(const Json& before, const Json& after) const;

	org::Store& store_;
	org::Clock clock_;
	std::function<void(const std::string&)> changed_;
};

//Markdown の「## 見出し」の中身。無い・空なら nullopt
std::optional<std::string> markdown_section(const std::string& markdown, const std::string& heading);

} // namespace concordia::director
