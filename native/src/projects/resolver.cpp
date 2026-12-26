// Domain: project-code-registry
#include "projects/resolver.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::projects {

namespace {

//workspace root (Castra) の project code。単独でない限り落とす
constexpr std::string_view kWorkspaceRootCode = "Ar";

std::string normalize_path(std::string_view value) {
	std::string out(value);
	std::replace(out.begin(), out.end(), '\\', '/');
	while (!out.empty() && out.back() == '/') out.pop_back();
	return lapilli::text::ascii_lower(out);
}

//TS: value.split(/[\\/]/).filter(Boolean).pop() ?? ""
std::string repo_leaf(std::string_view value) {
	std::string leaf;
	std::string current;
	for (const char c : value) {
		if (c == '/' || c == '\\') {
			if (!current.empty()) leaf = current;
			current.clear();
		} else {
			current += c;
		}
	}
	return current.empty() ? leaf : current;
}

//TS: leaf.replace(/^(?:\.wt-|wt-|\.worktree-)/i, "")
std::string normalize_worktree_leaf(const std::string& leaf) {
	for (const std::string_view prefix : {".wt-", "wt-", ".worktree-"}) {
		if (leaf.size() >= prefix.size() && lapilli::text::ascii_iequals(std::string_view(leaf).substr(0, prefix.size()), prefix)) {
			return leaf.substr(prefix.size());
		}
	}
	return leaf;
}

//TS の [a-z0-9_] (大小を無視するときは A-Z も)
bool word_char(char c, bool ignore_case) {
	if (c >= 'a' && c <= 'z') return true;
	if (ignore_case && c >= 'A' && c <= 'Z') return true;
	return (c >= '0' && c <= '9') || c == '_';
}

//TS: new RegExp(`(^|[^a-z0-9_])${escape(value)}([^a-z0-9_]|$)`, flags).test(text)
bool token_appears(std::string_view text, std::string_view value, bool ignore_case) {
	if (value.size() > text.size()) return false;
	for (std::size_t at = 0; at + value.size() <= text.size(); ++at) {
		const std::string_view part = text.substr(at, value.size());
		if (ignore_case ? !lapilli::text::ascii_iequals(part, value) : part != value) continue;
		if (at > 0 && word_char(text[at - 1], ignore_case)) continue;
		const std::size_t end = at + value.size();
		if (end < text.size() && word_char(text[end], ignore_case)) continue;
		return true;
	}
	return false;
}

std::size_t js_len(const std::string& value) {
	return lapilli::text::js_length(value);
}

} // namespace

ProjectResolver::ProjectResolver(const std::vector<ProjectCodeRow>& rows) : rows_(rows) {
	for (const auto& row : rows_) targets_.push_back(ProjectTarget{row.code, row.project, row.repo_path});
}

std::optional<ProjectTarget> ProjectResolver::target_for_repo(const std::string& repo_path) const {
	const std::string normalized = normalize_path(repo_path);
	for (const auto& row : rows_) {
		if (normalize_path(row.repo_path) == normalized) return ProjectTarget{row.code, row.project, row.repo_path};
	}
	const std::string leaf = lapilli::text::ascii_lower(normalize_worktree_leaf(repo_leaf(repo_path)));
	std::vector<const ProjectCodeRow*> sorted;
	for (const auto& row : rows_) sorted.push_back(&row);
	std::stable_sort(sorted.begin(), sorted.end(), [](const auto* a, const auto* b) { return js_len(b->project) < js_len(a->project); });
	for (const auto* row : sorted) {
		const std::string project = lapilli::text::ascii_lower(row->project);
		if (leaf == project || leaf.rfind(project + "-", 0) == 0) return ProjectTarget{row->code, row->project, row->repo_path};
	}
	return std::nullopt;
}

std::string ProjectResolver::code_for_repo(const std::string& repo_path) const {
	if (auto target = target_for_repo(repo_path)) return target->code;
	const std::string leaf = repo_leaf(repo_path);
	return leaf.empty() ? std::string("Session") : leaf;
}

std::vector<std::string> ProjectResolver::codes_for_repos(const std::vector<std::string>& repo_paths) const {
	std::vector<std::string> codes;
	for (const auto& repo_path : repo_paths) {
		const auto target = target_for_repo(repo_path);
		if (target && !target->code.empty() && std::find(codes.begin(), codes.end(), target->code) == codes.end()) codes.push_back(target->code);
	}
	if (codes.size() > 1) codes.erase(std::remove(codes.begin(), codes.end(), std::string(kWorkspaceRootCode)), codes.end());
	return codes;
}

std::optional<ProjectTarget> ProjectResolver::target_from_text(const std::string& title, const std::string& body) const {
	const std::string text = title + "\n" + body;
	const auto exact = [this](const std::string& code) -> const ProjectTarget* {
		for (const auto& target : targets_) {
			if (target.code == code) return &target;
		}
		return nullptr;
	};
	//TS: text.matchAll(/\[([^\]]+)]/g)
	std::size_t at = 0;
	while (at < text.size()) {
		const std::size_t open = text.find('[', at);
		if (open == std::string::npos) break;
		const std::size_t close = text.find(']', open + 1);
		if (close == std::string::npos) break;
		if (close == open + 1) {
			at = open + 1;
			continue;
		}
		const std::string code = lapilli::text::js_trim(std::string_view(text).substr(open + 1, close - open - 1));
		if (!code.empty()) {
			if (const auto* target = exact(code)) return *target;
		}
		at = close + 1;
	}
	std::vector<const ProjectTarget*> by_code;
	for (const auto& target : targets_) by_code.push_back(&target);
	std::stable_sort(by_code.begin(), by_code.end(), [](const auto* a, const auto* b) { return js_len(b->code) < js_len(a->code); });
	for (const auto* target : by_code) {
		if (token_appears(text, target->code, false)) return *target;
	}
	std::vector<const ProjectTarget*> by_project;
	for (const auto& target : targets_) by_project.push_back(&target);
	std::stable_sort(by_project.begin(), by_project.end(), [](const auto* a, const auto* b) { return js_len(b->project) < js_len(a->project); });
	for (const auto* target : by_project) {
		if (token_appears(text, target->project, true)) return *target;
	}
	return std::nullopt;
}

std::vector<CaseCollisionWarning> case_collision_warnings(const std::string& code, const std::vector<std::string>& registered) {
	const std::string folded = lapilli::text::ascii_lower(code);
	std::vector<std::string> conflicts;
	for (const auto& other : registered) {
		if (other != code && lapilli::text::ascii_lower(other) == folded) conflicts.push_back(other);
	}
	if (conflicts.empty()) return {};
	std::sort(conflicts.begin(), conflicts.end(), [](const auto& a, const auto& b) { return lapilli::text::js_compare(a, b) < 0; });
	return {CaseCollisionWarning{code, std::move(conflicts)}};
}

} // namespace concordia::projects
