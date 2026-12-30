// Domain: gen5-flow
// プロジェクトコードの照合 (TS 版 src/playtest-review/project-code.ts の写し)。
// 大小を無視した一致は「1 件に決まるとき」だけ採る。大小の比べ方は ASCII (登録コードは ASCII の前提)。
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace concordia::gen5 {

struct ProjectCodeCandidate {
	std::string code;
	std::string project;
};

//1. 登録コードと完全一致すればそのまま
//2. コードかプロジェクト名が大小を無視して一致する登録がちょうど 1 件なら、その登録コード
//3. それ以外は渡されたまま
std::string resolve_project_code(std::string_view game_id, const std::vector<ProjectCodeCandidate>& registered);

} // namespace concordia::gen5
