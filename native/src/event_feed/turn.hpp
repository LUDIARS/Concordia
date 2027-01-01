// Domain: event-feed
// 1 つの取引の中で、印を見て出来事を足す所。ledger.cpp と followers.cpp と sights.cpp だけが使う。
// Thread-safety: 1 つの取引の中だけで使う。
#pragma once
#include "event_feed/event.hpp"
#include "org/store.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace concordia::event_feed {

struct Turn {
	org::Tx& tx;
	std::int64_t now = 0;
	std::int64_t born = 0;	//この台帳を作った時刻
	std::int64_t cutoff = 0;	//これより古い出来事は残さない

	struct Mark {
		std::string value;
		std::int64_t touched_at = 0;
	};

	//残したら true。保存期間より古い物と、同じ鍵のある物は残さない
	bool add(Event event) const;
	[[nodiscard]] std::optional<Mark> mark(const std::string& name) const;
	[[nodiscard]] std::optional<std::int64_t> number(const std::string& name) const;
	//頭が prefix の印 (名前の残り, 中身)
	[[nodiscard]] std::vector<std::pair<std::string, Mark>> marks(const std::string& prefix) const;
	void set(const std::string& name, const std::string& value) const;
	void drop(const std::string& name) const;
	//表 table の数の列の、いちばん大きい値
	[[nodiscard]] std::int64_t largest(const std::string& table, const std::string& column, const std::string& where = "1=1", const std::vector<Json>& params = {}) const;
};

//決まった語だけを通す (英小文字で始まる、英小文字・数字・_ と -)。文は残さない
std::optional<std::string> plain_word(const std::optional<std::string>& value);

//"owner/repo" の後ろ
std::string repository_name(const std::string& repository);
//PR の題。鍵に見える物が混ざっていれば nullopt
std::optional<std::string> safe_title(const std::string& title);

} // namespace concordia::event_feed
