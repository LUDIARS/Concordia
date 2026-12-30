// Domain: github-issue-workflow
#include "github_issues/gateway.hpp"

#include "github_issues/domain.hpp"
#include "shared/text.hpp"

#include <lapilli/fs.hpp>
#include <lapilli/process.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace concordia::github_issues {

namespace {

namespace fs = std::filesystem;

std::string text_at(const Json& row, const char* key) {
	const auto it = row.is_object() ? row.find(key) : row.end();
	return row.is_object() && it != row.end() && it->is_string() ? it->get<std::string>() : std::string();
}

//本文を置く使い捨てのファイル。自分だけが読めるディレクトリに作り、必ず消す
class BodyFile {
public:
	explicit BodyFile(const std::string& body) : dir_(fs::temp_directory_path() / ("cc-github-" + shared::random_uuid())) {
		if (!fs::create_directory(dir_)) throw std::runtime_error("temporary directory already exists");
		fs::permissions(dir_, fs::perms::owner_all);
		std::ofstream out(path(), std::ios::binary);
		out << body;
		if (!out.flush()) {
			cleanup();
			throw std::runtime_error("comment body could not be written");
		}
	}
	~BodyFile() { cleanup(); }
	BodyFile(const BodyFile&) = delete;
	BodyFile& operator=(const BodyFile&) = delete;
	[[nodiscard]] std::string path() const { return (dir_ / "body.md").string(); }

private:
	void cleanup() const {
		std::error_code ignored;
		fs::remove_all(dir_, ignored);
	}
	fs::path dir_;
};

} // namespace

std::vector<GhIssue> Gateway::labeled_issues(const std::string& repo_origin, const std::string& label) const {
	const auto parsed = lapilli::json::parse(run_({"issue", "list", "--repo", repo_origin, "--label", label, "--state", "open", "--limit", "50", "--json", "number,title,body,url,labels,author"},
		pr::kGhDefaultTimeout, pr::kGhDefaultMaxBuffer));
	std::vector<GhIssue> out;
	if (!parsed.is_array()) return out;
	for (const auto& row : parsed) {
		if (!row.is_object() || !row.value("number", Json(nullptr)).is_number_integer()) continue;
		GhIssue issue{row.at("number").get<std::int64_t>(), text_at(row, "title"), text_at(row, "body"), text_at(row, "url"), {}, text_at(row.value("author", Json(nullptr)), "login")};
		const auto labels = row.value("labels", Json(nullptr));
		if (labels.is_array()) {
			for (const auto& item : labels) {
				if (item.is_object() && item.contains("name") && item.at("name").is_string()) issue.labels.push_back(item.at("name").get<std::string>());
			}
		}
		out.push_back(std::move(issue));
	}
	return out;
}

std::optional<std::string> Gateway::label_actor(const std::string& repo_origin, std::int64_t issue_number, const std::string& label) const {
	const auto parsed = lapilli::json::parse(run_({"api", "--method", "GET", "--paginate", "--slurp", "repos/" + repo_origin + "/issues/" + std::to_string(issue_number) + "/events", "-f", "per_page=100"},
		pr::kGhDefaultTimeout, pr::kGhDefaultMaxBuffer));
	if (!parsed.is_array()) return std::nullopt;
	std::vector<Json> events;
	for (const auto& page : parsed) {
		if (page.is_array()) events.insert(events.end(), page.begin(), page.end());
		else events.push_back(page);
	}
	for (auto it = events.rbegin(); it != events.rend(); ++it) {
		if (text_at(*it, "event") != "labeled") continue;
		const auto attached = it->value("label", Json(nullptr));
		if (!attached.is_object() || !attached.contains("name") || !attached.at("name").is_string() || !same_label(attached.at("name").get<std::string>(), label)) continue;
		auto actor = text_at(it->value("actor", Json(nullptr)), "login");
		return lapilli::text::js_trim(actor).empty() ? std::nullopt : std::optional(std::move(actor));
	}
	return std::nullopt;
}

void Gateway::comment(const std::string& repo_origin, std::int64_t issue_number, const std::string& body) const {
	const BodyFile file(body);
	run_({"issue", "comment", std::to_string(issue_number), "--repo", repo_origin, "--body-file", file.path()}, pr::kGhDefaultTimeout, pr::kGhDefaultMaxBuffer);
}

std::string Gateway::create_pull_request(const NewPullRequest& input) const {
	const BodyFile file(input.body);
	const auto out = run_({"pr", "create", "--repo", input.repo_origin, "--head", input.head, "--base", input.base, "--title", input.title, "--body-file", file.path()},
		std::chrono::milliseconds(60000), pr::kGhDefaultMaxBuffer);
	std::size_t start = 0;
	while (start < out.size()) {
		const auto end = std::min(out.find_first_of(" \t\r\n", start), out.size());
		if (out.compare(start, 8, "https://") == 0) return out.substr(start, end - start);
		start = end + 1;
	}
	//標準出力は何が入るか分からないので、文に写さない
	throw std::runtime_error("gh pr create did not return a URL");
}

Exec process_exec() {
	return [](const std::vector<std::string>& argv, const std::string& cwd) {
		lapilli::process::Spec spec;
		spec.argv = argv;
		spec.cwd = lapilli::fs::from_utf8(cwd);
		spec.timeout = std::chrono::milliseconds(120000);
		spec.max_stdout = 4u << 20;
		spec.max_stderr = 64u << 10;
		spec.stderr_tail_only = true;
		const auto result = lapilli::process::run(spec);
		//出力は手元のパスを含みうるので、文に写さない
		if (result.spawn_error) throw std::runtime_error("revisor push could not start");
		if (result.timed_out) throw std::runtime_error("revisor push timed out");
		if (result.output_overflow || result.exit_code != 0) throw std::runtime_error("revisor push failed (exit " + std::to_string(result.exit_code) + ")");
	};
}

void push_branch(const Exec& exec, const std::optional<std::string>& revisor_cwd, const std::string& repo_path, const std::string& branch, const std::string& actor) {
	if (!revisor_cwd || revisor_cwd->empty()) throw std::runtime_error("Revisor CLI が見つからない (Excubitor catalog に revisor の cwd が無い)");
	exec({"node", lapilli::fs::to_utf8(lapilli::fs::from_utf8(*revisor_cwd) / "src" / "cli.mjs"), "push", "--repo", repo_path, "--branch", branch, "--actor", actor}, repo_path);
}

} // namespace concordia::github_issues
