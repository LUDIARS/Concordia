// Domain: nexus-intake
#include "nexus/line_diff.hpp"

#include <algorithm>
#include <cstdint>

namespace concordia::nexus {

namespace {

constexpr std::size_t kMaxCells = 4'000'000;	//表の大きさ (4 バイトずつで 16MB まで)

//改行で分ける。末尾の改行の後ろの空は行に数えない
std::vector<std::string_view> lines_of(std::string_view text) {
	std::vector<std::string_view> out;
	while (!text.empty()) {
		const auto end = text.find('\n');
		out.push_back(text.substr(0, end));
		if (end == std::string_view::npos) break;
		text.remove_prefix(end + 1);
	}
	return out;
}

} // namespace

LineDiff diff_lines(std::string_view before, std::string_view after) {
	const auto a = lines_of(before);
	const auto b = lines_of(after);
	LineDiff out;
	const auto push = [&](char op, std::string_view text) {
		out.lines.push_back({op, std::string(text)});
		out.added += op == '+';
		out.removed += op == '-';
	};
	std::size_t head = 0;
	while (head < a.size() && head < b.size() && a[head] == b[head]) ++head;
	std::size_t tail = 0;
	while (tail < a.size() - head && tail < b.size() - head && a[a.size() - 1 - tail] == b[b.size() - 1 - tail]) ++tail;
	for (std::size_t i = 0; i < head; ++i) push(' ', a[i]);
	const std::size_t rows = a.size() - head - tail;
	const std::size_t columns = b.size() - head - tail;
	std::size_t i = 0;
	std::size_t j = 0;
	out.coarse = rows > 0 && columns > 0 && rows + 1 > kMaxCells / (columns + 1);
	if (!out.coarse && rows > 0 && columns > 0) {
		//common[i][j] = a の i 行め以降と b の j 行め以降の、最長共通部分列の長さ
		std::vector<std::uint32_t> common((rows + 1) * (columns + 1), 0);
		const auto at = [&](std::size_t row, std::size_t column) -> std::uint32_t& { return common[row * (columns + 1) + column]; };
		for (std::size_t row = rows; row-- > 0;) {
			for (std::size_t column = columns; column-- > 0;) {
				at(row, column) = a[head + row] == b[head + column] ? at(row + 1, column + 1) + 1 : std::max(at(row + 1, column), at(row, column + 1));
			}
		}
		while (i < rows && j < columns) {
			if (a[head + i] == b[head + j]) {
				push(' ', a[head + i]);
				++i;
				++j;
			} else if (at(i + 1, j) >= at(i, j + 1)) push('-', a[head + i++]);
			else push('+', b[head + j++]);
		}
	}
	while (i < rows) push('-', a[head + i++]);
	while (j < columns) push('+', b[head + j++]);
	for (std::size_t k = 0; k < tail; ++k) push(' ', a[a.size() - tail + k]);
	return out;
}

} // namespace concordia::nexus
