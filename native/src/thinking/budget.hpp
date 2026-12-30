// Domain: delegated-thinking
// 委託する仕事の費用の上限 (spec/feature/delegated-thinking.md の 2 章)。台帳はこの口だけを知り、単価や上限の持ち方は知らない。
//   - 環境に渡す直前に、その仕事の一番大きい費用を予約する。通らなければ渡さず、頼んだ機能に予算で止めたと答える
//   - 環境が返した使用量で精算する。分からなければ、予約した額のまま使ったことにする (少なく数えない)
#pragma once
#include "thinking/desk.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace concordia::thinking {

struct Hold {
	std::string id;	//空なら通らなかった
	std::string reason;	//通らなかった理由の符号
};

//Thread-safety: 実装は thread-safe にする
class Budget {
public:
	virtual ~Budget() = default;
	//今は頼んでも通らないと分かっているときの理由。何も記録しない
	virtual std::optional<std::string> refusal() = 0;
	//一番大きい費用の見積もり。中身は reserve だけが読む
	[[nodiscard]] virtual Json estimate(const Work& work) const = 0;
	virtual Hold reserve(const std::string& feature, const Json& estimate, std::int64_t ttl_ms) = 0;
	//1 回だけ効く。usage が null なら予約した額のまま。model が空なら頼んだモデル
	virtual void settle(const std::string& id, const std::string& model, const Json& usage) = 0;
	//始めなかった仕事の予約を、使わなかったことにする
	virtual void release(const std::string& id) = 0;
};

} // namespace concordia::thinking
