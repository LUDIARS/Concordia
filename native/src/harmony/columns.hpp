// Domain: control-cards
// 盤の値の入れ物。1 つの値を書くのは持ち主の 1 人だけで、ほかは見るだけ。宣言から作った盤 (tools/harmony/harmony_gen.cpp) が使う。
//   Column  行ごとに 1 つの値。行ごとに、最後に変わった印を持つ
//   One     全体で 1 つの値
//   remake  相手の変わった行だけを作り直す。どこまで見たかは、作る側の列が持つ
// Thread-safety: 盤は 1 本の糸から使う
#pragma once
#include <algorithm>
#include <array>
#include <concepts>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace concordia::harmony {

using Row = std::uint32_t;
using Mark = std::uint64_t;	//変わるたびに 1 つ増える
inline constexpr std::size_t kMaxWatched = 4;

//この間だけ正しい値。外れたら、相手が変わっていなくても作り直す
template <class T>
concept Dated = requires(const T& value) {
	{ value.from } -> std::convertible_to<std::int64_t>;
	{ value.until } -> std::convertible_to<std::int64_t>;
};

template <class T>
bool same(const T& a, const T& b) {
	if constexpr (std::equality_comparable<T>) return a == b;
	else return false;	//比べられない値は、入れ直したら変わった事にする
}

template <class T>
struct Column {
	struct Change {
		std::vector<Row> rows;
		std::vector<T> next;
		std::array<Mark, kMaxWatched> saw{};
		void put(Row row, T value) {
			rows.push_back(row);
			next.push_back(std::move(value));
		}
	};

	std::vector<T> all;
	std::vector<Mark> changed_at;
	Mark mark = 0;
	std::array<Mark, kMaxWatched> saw{};	//見ている相手ごとに、どこまで見たか

	[[nodiscard]] const T& operator[](Row row) const { return all[row]; }
	void take(Change&& change) {
		saw = change.saw;
		if (change.rows.empty()) return;
		if (const std::size_t size = std::ranges::max(change.rows) + 1; size > all.size()) {
			all.resize(size);
			changed_at.resize(size);
		}
		bool any = false;
		for (std::size_t i = 0; i < change.rows.size(); ++i) {
			const auto row = change.rows[i];
			if (!same(all[row], change.next[i])) {
				changed_at[row] = mark + 1;
				any = true;
			}
			all[row] = std::move(change.next[i]);
		}
		if (any) ++mark;
	}
};

template <class T>
struct One {
	using Change = std::optional<T>;	//空なら、変わらない

	T all{};
	Mark mark = 0;
	Mark saw = 0;	//見ている相手の印を足した物。印は増えるだけなので、変われば必ず増える

	void take(Change&& change) {
		if (!change) return;
		if (!same(all, *change)) ++mark;
		all = std::move(*change);
	}
};

//見ている列のどれかが変わった行だけ、make(row) で作り直す。now は Dated の値だけに渡す
template <class T, class Make, class... Seen>
typename Column<T>::Change remake(const Column<T>& own, std::int64_t now, const Make& make, const Column<Seen>&... seen) {
	static_assert(sizeof...(Seen) <= kMaxWatched);
	typename Column<T>::Change out;
	out.saw = {seen.mark...};
	const auto count = static_cast<Row>(std::min({seen.all.size()...}));
	if (!Dated<T> && out.saw == own.saw && own.all.size() >= count) return out;	//相手がどれも変わっていない
	for (Row row = 0; row < count; ++row) {
		std::size_t i = 0;
		bool behind = row >= own.all.size() || ((seen.changed_at[row] > own.saw[i++]) || ...);
		if constexpr (Dated<T>) behind = behind || now < own.all[row].from || now >= own.all[row].until;
		if (behind) out.put(row, make(row));
	}
	return out;
}

//見ている物のどれかが変わった時だけ、全体を作り直す
template <class T, class Make, class... Seen>
typename One<T>::Change remake_one(One<T>& own, const Make& make, const Seen&... seen) {
	const Mark now = (seen.mark + ...);
	if (own.saw == now) return std::nullopt;
	own.saw = now;
	return make();
}

} // namespace concordia::harmony
