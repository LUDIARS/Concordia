// Domain: nexus-intake
// 2 つの文の行ごとの差分 (提案を人が見比べるため)。最長共通部分列で求める。変わった所が大きすぎれば、その部分は全部消して全部足した形にする。
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace concordia::nexus {

struct DiffLine {
	char op = ' ';	//' ' 同じ、'-' 前だけ、'+' 後だけ
	std::string text;
	bool operator==(const DiffLine&) const = default;
};
struct LineDiff {
	std::vector<DiffLine> lines;
	std::size_t added = 0;
	std::size_t removed = 0;
	bool coarse = false;	//大きすぎて細かく比べなかった
};
LineDiff diff_lines(std::string_view before, std::string_view after);

} // namespace concordia::nexus
