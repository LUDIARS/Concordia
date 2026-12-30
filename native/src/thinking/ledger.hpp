// Domain: delegated-thinking
// 考える仕事の台帳 (spec/feature/delegated-thinking.md)。管制の機能が頼み、環境のワーカーが取り次ぐ Nexus が考えて返す。管制は AI を呼ばない。
//   - 同じ feature と key の仕事は 1 つ。答えを頼んだ側が受け取るまで残り、管制が上げ直しても続く
//   - 1 つの仕事を渡す相手は 1 つだけ。返事が無くても別の環境へ渡し直さない (二重に払わないため)。時間を過ぎれば unknown の失敗にする
//   - 環境の PC で読む仕事 (ReadWork) も同じ台帳で渡す。受けるのは、その種類を読めると言った環境だけで、費用は見ない
//   - 環境から受けるのは決めた形だけ。入力のハッシュ・モデルの版・使用量を確かめる
//   - 頼んだ側が受け取った、または待つのをやめた仕事からは、入力と答えの本文を消す
//   - 費用の上限は、環境に渡す直前に予約し、返ってきた使用量で精算する (thinking/budget.hpp)
// Thread-safety: thread-safe。どの口も待たない
#pragma once
#include "org/store.hpp"
#include "thinking/budget.hpp"
#include "thinking/desk.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace concordia::thinking {

void ensure_ledger_schema(lapilli::sqlite::Database& db);

//環境へ返す番号と本文
struct Answer {
	int status = 200;
	Json body = Json::object();
};

class Ledger : public Desk {
public:
	struct Options {
		org::Clock clock;
		std::function<bool()> open;	//仕事を受ける環境が登録されているか
		std::function<void(const std::string&)> log;	//番号と符号だけを書く
		Budget* budget = nullptr;	//無ければ費用を確かめない
	};
	Ledger(lapilli::sqlite::Database db, Options options);

	//---- 頼む側
	[[nodiscard]] std::optional<std::string> unavailable() const override { return options_.open() ? std::nullopt : std::optional<std::string>("closed"); }
	std::optional<Reply> ask(const Work& work) override;
	std::optional<Reply> read(const ReadWork& work) override;
	[[nodiscard]] bool delegated() const override { return true; }
	void cancel(const std::string& feature, const std::string& key) override;
	[[nodiscard]] std::string waiting_notice(const std::string& feature, const std::string& key) override;

	//---- 環境の側。worker は、運んだ道が確かめた環境の名前。params は {op, claim, …}
	//claim は環境が作る乱数で、その仕事の鍵になる。同じ claim で聞き直すと、同じ仕事が返る
	Answer answer(const std::string& worker, const Json& params);

	//{waiting, running, overdue, oldestWaitingAt}
	Json view();

private:
	//台帳に置く仕事。read が空なら考える仕事
	struct Order {
		std::string feature;
		std::string key;
		std::string read;
		std::string role;
		bool structured = false;
		bool needs_web = false;
		bool needs_images = false;
		int timeout_ms = 0;
		std::optional<std::int64_t> wait_ms;
		std::string input;
		Json estimate;	//費用を見ない仕事なら null
	};
	template <class Make>
	std::optional<Reply> take(const std::string& feature, const std::string& key, Make&& make);
	Answer next(const std::string& worker, const std::string& claim, const Json& params);
	void refuse(const Json& row, const std::string& reason);
	Answer part(const Json& row, const Json& params) const;
	Answer beat(const Json& row);
	Answer finish(const Json& row, const Json& params);
	void drop_unasked(org::Tx& tx, std::int64_t now) const;
	[[nodiscard]] std::int64_t now() const { return options_.clock.now_ms(); }
	void log(const std::string& text) const;

	org::Store store_;
	Options options_;
	std::int64_t started_at_;
};

} // namespace concordia::thinking
