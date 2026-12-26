// Domain: gen5-flow
#include "gen5/project_code.hpp"

#include <lapilli/text.hpp>

#include <set>

namespace concordia::gen5 {

std::string resolve_project_code(std::string_view game_id, const std::vector<ProjectCodeCandidate>& registered) {
	for (const auto& row : registered) {
		if (row.code == game_id) return std::string(game_id);
	}
	const std::string folded = lapilli::text::ascii_lower(game_id);
	std::set<std::string> codes;
	for (const auto& row : registered) {
		if (lapilli::text::ascii_lower(row.code) == folded || lapilli::text::ascii_lower(row.project) == folded) codes.insert(row.code);
	}
	return codes.size() == 1 ? *codes.begin() : std::string(game_id);
}

} // namespace concordia::gen5
