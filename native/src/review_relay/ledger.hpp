// Domain: review-relay
// 審査の頼みの台帳 (spec/feature/review-relay.md)。管制が頼みを置き、決めたワーカーが同じ PC の Revisor に渡して、結果を返す。
//   - 管制は Revisor につながらず、Revisor の鍵も持たない。渡す・待つ・読むのはワーカー
//   - 頼む相手は、頼む時に名前で決まる 1 台だけ。答えが無くても、ほかのワーカーへ渡し直さない
//   - 同じ番号 (idempotencyKey) の頼みは 1 つ。中身が違えば断る
//   - 台帳が前へしか進まないので、子は覚えずに済み、返事を失っても同じ所からやり直せる
//   - 「通った」と書くのは、頼んだ時に受け付けた head の、終わった審査だけ。子の言葉を、台帳の側でもう一度照らす
// Thread-safety: thread-safe。DB を使えなければ throw する
#pragma once
#include "org/store.hpp"
#include "review_relay/ask.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace concordia::review_relay {

inline constexpr std::int64_t kWaitMs = 30LL * 60 * 1000;	//ワーカーが始めないまま、これを過ぎた頼みは流す (忘れた頃に審査を始めさせない)
inline constexpr std::int64_t kAskMs = 60LL * 60 * 1000;	//Revisor が受け付けたと言わないまま、これを過ぎたら、分からないまま閉じる
inline constexpr std::int64_t kSilentMs = 12LL * 60 * 60 * 1000;	//受け付けた後、ワーカーがこれだけ黙ったら、分からないまま閉じる
inline constexpr std::int64_t kKeepMs = 90LL * 24 * 60 * 60 * 1000;	//閉じた頼みを残す長さ
inline constexpr std::size_t kMostOpen = 50;	//1 台が抱える数

void ensure_schema(lapilli::sqlite::Database& db);

struct Answer {
	int status = 200;
	Json body = Json::object();
};

class Ledger {
public:
	struct Options {
		org::Clock clock;
		std::function<bool(const std::string& worker)> trusted;	//審査を任せたワーカーか (worker_gate::Tokens::reviews)
		std::function<void(const std::string&)> log;	//番号と符号だけ
	};
	Ledger(lapilli::sqlite::Database db, Options options);

	//---- 頼む側
	//{worker, kind, idempotencyKey, ask}。by は、確かめた後の人
	Answer order(const Json& body, const std::string& by);
	std::optional<Json> find(const std::string& id);
	//開いている物と、閉じた最近の物。新しい順
	Json list();

	//---- ワーカーの側。worker は、運んだ道が確かめた名前。本文は {contract, op, …}
	Answer answer(const std::string& worker, const std::string& body);

private:
	Answer work(const std::string& worker);
	Answer begin(const Json& row, const Json& params);
	Answer accepted(const Json& row, const Json& params);
	Answer close(const Json& row, const Json& params);
	void sweep(org::Tx& tx, std::int64_t now);
	[[nodiscard]] std::int64_t now() const { return options_.clock.now_ms(); }
	void log(const std::string& text) const;

	org::Store store_;
	Options options_;
};

} // namespace concordia::review_relay
