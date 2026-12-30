// Domain: parttimer-review-scheduling
#include "cron/sources.hpp"

#include "shared/iso_time.hpp"
#include "shared/number_text.hpp"

#include <lapilli/fs.hpp>
#include <lapilli/process.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace concordia::cron {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kManifests[] = {"package.json", "web/package.json", "Cargo.toml", "go.mod", "pyproject.toml", "requirements.txt", "vcpkg.json", "conanfile.txt", "Packages/manifest.json"};

bool all_of(std::string_view text, std::string_view more) {
	return !text.empty() && std::all_of(text.begin(), text.end(), [&](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || more.find(c) != std::string_view::npos; });
}
bool lower_hex(std::string_view text, std::size_t size) {
	return text.size() == size && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}
bool digits(std::string_view text) { return !text.empty() && text.find_first_not_of("0123456789") == std::string_view::npos; }

std::string read_file(const fs::path& path) {
	std::ifstream in(path, std::ios::binary);
	if (!in) throw std::runtime_error("cannot read " + lapilli::fs::to_utf8(path.filename()));
	std::stringstream out;
	out << in.rdbuf();
	return out.str();
}
fs::path under(const std::string& root, const std::string& rest) { return lapilli::fs::from_utf8(root) / lapilli::fs::from_utf8(rest); }

Json text_at(const Json& row, const char* key) {
	if (!row.contains(key) || !row.at(key).is_string()) return nullptr;
	const auto text = lapilli::text::js_trim(row.at(key).get<std::string>());
	return text.empty() ? Json(nullptr) : Json(text);
}
//YYYY-MM-DD の形か
bool is_date(std::string_view text) {
	return text.size() == 10 && text[4] == '-' && text[7] == '-' && digits(text.substr(0, 4)) && digits(text.substr(5, 2)) && digits(text.substr(8, 2));
}

Json pick(const Json& packages) {
	Json out = Json::object();
	if (!packages.is_object()) return out;
	for (const auto& [name, spec] : packages.items()) {
		if (!spec.is_string()) continue;
		const auto text = spec.get<std::string>();
		if (lapilli::text::js_length(text) > 80) continue;
		const auto bare = std::string_view(name);
		const auto slash = bare.starts_with('@') ? bare.find('/') : std::string_view::npos;
		const bool named = slash == std::string_view::npos ? all_of(bare, "._~-") : all_of(bare.substr(1, slash - 1), "._~-") && all_of(bare.substr(slash + 1), "._~-");
		if (!named) continue;
		//ローカルのパスや資格情報を含みうる指定は、種類だけを残す
		const auto lower = lapilli::text::ascii_lower(text);
		static constexpr std::string_view kLocal[] = {"file:", "link:", "git+", "git:", "ssh:", "http:", "https:"};
		const bool local = std::any_of(std::begin(kLocal), std::end(kLocal), [&](std::string_view prefix) { return lower.starts_with(prefix); });
		out[name] = local ? text.substr(0, text.find(':')) + ":" : text;
	}
	return out;
}

} // namespace

std::optional<std::string> git_read(const std::string& repo_path, const std::vector<std::string>& args) {
	lapilli::process::Spec spec;
	spec.argv = {"git", "-C", repo_path};
	spec.argv.insert(spec.argv.end(), args.begin(), args.end());
	spec.timeout = std::chrono::milliseconds(10'000);
	spec.max_stdout = 1u << 20;
	spec.max_stderr = 16u << 10;
	spec.stderr_tail_only = true;
	try {
		const auto result = lapilli::process::run(spec);
		return result.ok() ? std::optional(lapilli::text::js_trim(result.out)) : std::nullopt;
	} catch (const std::exception&) {
		return std::nullopt;
	}
}

std::vector<MapRepo> parse_service_map(const Json& raw) {
	if (!raw.is_object() || !raw.contains("repos") || !raw.at("repos").is_array()) throw std::runtime_error("service-map.json has no repos array");
	std::vector<MapRepo> out;
	for (const auto& repo : raw.at("repos")) {
		if (!repo.is_object() || !repo.contains("name") || !repo.at("name").is_string() || !all_of(repo.at("name").get<std::string>(), "._-")) continue;
		MapRepo row;
		row.name = repo.at("name").get<std::string>();
		if (repo.contains("code") && repo.at("code").is_string()) row.code = repo.at("code").get<std::string>();
		row.daily_review = repo.contains("daily_review") && repo.at("daily_review") == Json(true);
		out.push_back(std::move(row));
	}
	return out;
}
std::vector<MapRepo> read_service_map(const std::string& root) { return parse_service_map(lapilli::json::parse(read_file(under(root, "LUDIARS/service-map.json")))); }

std::vector<Json> parse_articles(const Json& raw) {
	if (!raw.is_object() || !raw.contains("articles") || !raw.at("articles").is_array()) throw std::runtime_error("ai-note cache has no articles array");
	std::vector<Json> out;
	for (const auto& article : raw.at("articles")) {
		if (!article.is_object() || text_at(article, "title").is_null()) continue;
		auto page = article.contains("page_id") && article.at("page_id").is_string() ? article.at("page_id").get<std::string>() : std::string();
		std::erase(page, '-');
		const auto reviewed = text_at(article, "last_reviewed");
		out.push_back(Json{{"title", text_at(article, "title")}, {"section", text_at(article, "section")}, {"universality", text_at(article, "universality")},
			{"lastReviewed", reviewed.is_string() && is_date(reviewed.get<std::string>()) ? reviewed : Json(nullptr)}, {"note", text_at(article, "note")},
			{"url", lower_hex(page, 32) ? Json("https://www.notion.so/" + page) : Json(nullptr)}});
	}
	return out;
}
std::vector<Json> read_articles(const std::string& root) { return parse_articles(lapilli::json::parse(read_file(under(root, "fable/ai-note-review/cache.json")))); }

Json parse_numstat(const std::string& text) {
	Json out = Json::array();
	for (auto line : lapilli::text::split(text, '\n')) {
		if (line.ends_with('\r')) line.pop_back();
		const auto first = line.find('\t');
		const auto second = first == std::string::npos ? first : line.find('\t', first + 1);
		if (second == std::string::npos || second + 1 >= line.size()) continue;
		const auto added = line.substr(0, first);
		const auto deleted = line.substr(first + 1, second - first - 1);
		const auto count = [](const std::string& value) { return value == "-" ? Json(nullptr) : Json(shared::require_integer<long long>(value)); };
		if ((added != "-" && !digits(added)) || (deleted != "-" && !digits(deleted))) continue;
		out.push_back(Json{{"path", line.substr(second + 1)}, {"added", count(added)}, {"deleted", count(deleted)}});
	}
	return out;
}

std::vector<Json> read_review_targets(const std::string& root, const std::vector<MapRepo>& repos, const GitRead& git) {
	std::vector<Json> out;
	for (const auto& repo : repos) {
		if (!repo.daily_review) continue;
		const auto path = lapilli::fs::to_utf8(under(root, repo.name));
		const auto head_text = git(path, {"rev-parse", "--verify", "refs/heads/main"});
		const auto head = head_text && lower_hex(*head_text, 40) ? Json(*head_text) : Json(nullptr);
		Json previous = nullptr;
		Json reviewed_at = nullptr;
		try {
			const auto latest = lapilli::json::parse(read_file(under(root, "Review/" + repo.name + "/latest.json")));
			if (latest.is_object()) {
				if (latest.contains("head") && latest.at("head").is_string() && lower_hex(latest.at("head").get<std::string>(), 40)) previous = latest.at("head");
				if (latest.contains("reviewed_at") && latest.at("reviewed_at").is_string()) reviewed_at = latest.at("reviewed_at");
			}
		} catch (const std::exception&) {
			//初めてなら前回の記録は無い。前回なしとして渡す
		}
		Json commits = nullptr;
		Json files = Json::array();
		if (!head.is_null() && !previous.is_null()) {
			if (head == previous) commits = 0;
			else {
				const auto range = previous.get<std::string>() + ".." + head.get<std::string>();
				if (const auto count = git(path, {"rev-list", "--count", range}); count && digits(*count)) commits = shared::require_integer<long long>(*count);
				files = parse_numstat(git(path, {"diff", "--numstat", "--no-renames", range}).value_or(""));
			}
		}
		out.push_back(Json{{"repo", repo.name}, {"code", org::or_null(repo.code)}, {"head", head}, {"previousHead", previous}, {"reviewedAt", reviewed_at}, {"commits", commits}, {"files", files}});
	}
	return out;
}

std::optional<std::string> github_url(const std::string& origin, const std::string& org) {
	auto rest = lapilli::text::js_trim(origin);
	bool known = false;
	for (const std::string prefix : {"https://github.com/", "git@github.com:", "ssh://git@github.com/"}) {
		if (!rest.starts_with(prefix)) continue;
		rest = rest.substr(prefix.size());
		known = true;
		break;
	}
	if (rest.ends_with('/')) rest.pop_back();
	const auto slash = rest.find('/');
	if (!known || slash == std::string::npos) return std::nullopt;
	const auto owner = rest.substr(0, slash);
	auto repo = rest.substr(slash + 1);
	if (repo.size() > 4 && repo.ends_with(".git")) repo.resize(repo.size() - 4);
	if (!all_of(owner, "-") || !all_of(repo, "._-") || !lapilli::text::ascii_iequals(owner, lapilli::text::js_trim(org))) return std::nullopt;
	return "https://github.com/" + owner + "/" + repo;
}

std::optional<Json> parse_declarations(const std::string& manifest, const std::string& text) {
	const auto parsed = lapilli::json::try_parse(text);
	if (!parsed || !parsed->is_object()) return std::nullopt;
	return Json{{"manifest", manifest}, {"dependencies", pick(parsed->value("dependencies", Json()))}, {"dev_dependencies", pick(parsed->value("devDependencies", Json()))}};
}

std::vector<Json> read_dependency_repos(const std::string& root, const std::vector<MapRepo>& repos, const std::string& org, const GitRead& git) {
	if (lapilli::text::js_trim(org).empty()) throw std::runtime_error("github org is not configured; cannot tell public repositories");
	std::vector<Json> out;
	for (const auto& repo : repos) {
		const auto path = under(root, repo.name);
		const auto cwd = lapilli::fs::to_utf8(path);
		const auto origin = git(cwd, {"remote", "get-url", "origin"});
		const auto url = origin ? github_url(*origin, org) : std::nullopt;
		if (!url) continue;
		Json manifests = Json::array();
		Json declarations = Json::array();
		for (const auto candidate : kManifests) {
			const std::string name(candidate);
			std::error_code error;
			if (!fs::exists(path / lapilli::fs::from_utf8(name), error)) continue;
			manifests.push_back(*url + "/blob/main/" + name);
			if (!name.ends_with("package.json")) continue;
			const auto text = git(cwd, {"show", "main:" + name});
			if (!text || text->empty()) continue;
			if (auto declared = parse_declarations(name, *text)) declarations.push_back(std::move(*declared));
		}
		out.push_back(Json{{"name", repo.name}, {"code", org::or_null(repo.code)}, {"url", *url}, {"manifests", manifests}, {"declarations", declarations}});
	}
	return out;
}

Json kaizen_facts(org::Tx& tx, const KaizenDay& day) {
	const auto names = lapilli::json::stringify(Json(known_job_names()));	//ジョブの名前と委託の名前は同じ
	const std::string failed = "status IN ('failed', 'spawn_failed') AND finished_at >= ? AND finished_at < ?";
	const bool runs = tx.has_table("delegation_runs");
	Json out{{"failed_runs", Json::array()}, {"failed_cron_jobs", Json::array()}, {"human_waiting", 0}, {"instruction_requeues", nullptr}, {"hook_denials", Json::array()}};
	if (runs) {
		out["failed_runs"] = tx.query("SELECT CASE WHEN call_name IN (SELECT value FROM json_each(?)) THEN call_name ELSE 'other' END AS call_name, "
			"CASE WHEN status = 'spawn_failed' THEN 'spawn_failed' WHEN error IS NULL OR trim(error) = '' THEN 'unspecified' "
			"WHEN lower(error) LIKE '%timeout%' OR lower(error) LIKE '%timed out%' THEN 'timeout' WHEN lower(error) LIKE '%rate_limit%' OR lower(error) LIKE '%rate limit%' THEN 'rate_limit' "
			"WHEN lower(error) LIKE '%unauthorized%' OR lower(error) LIKE '%authentication%' THEN 'auth' ELSE 'failed' END AS reason, count(*) AS count "
			"FROM delegation_runs WHERE " + failed + " GROUP BY 1, 2 ORDER BY count DESC, call_name, reason", {names, day.start, day.end});
	}
	std::vector<Json> params;
	if (runs) params = {day.start, day.end};
	params.insert(params.end(), {shared::format_iso_ms(day.start), shared::format_iso_ms(day.end), names});
	out["failed_cron_jobs"] = tx.query("WITH failures(job) AS (" +
		(runs ? "SELECT substr(triggered_by, 6, instr(substr(triggered_by, 6) || ':', ':') - 1) FROM delegation_runs WHERE " + failed + " AND substr(triggered_by, 1, 5) = 'cron:' UNION ALL " : std::string()) +
		"SELECT json_extract(params, '$.job') FROM agent_instructions WHERE status = 'failed' AND finished_at >= ? AND finished_at < ? AND json_valid(params) "
		"AND substr(json_extract(params, '$.dedupe_key'), 1, 5) = 'cron:') SELECT job, count(*) AS count FROM failures WHERE job IN (SELECT value FROM json_each(?)) GROUP BY job ORDER BY count DESC, job", params);
	const auto count = [&](const std::string& sql, const std::vector<Json>& values) {
		const auto row = tx.first(sql, values);
		return row ? row->at("count") : Json(nullptr);
	};
	if (tx.has_table("control_cards")) {
		out["human_waiting"] = count("SELECT count(*) AS count FROM control_cards WHERE raised_at < ? AND (closed_at IS NULL OR closed_at >= ?) AND (discarded_at IS NULL OR discarded_at >= ?)", {day.end, day.end, day.end});
	}
	//数え始める前の日は「分からない」
	if (tx.has_table("schema_migrations")) {
		out["instruction_requeues"] = count("SELECT CASE WHEN applied_at <= ? THEN COALESCE((SELECT count FROM agent_instruction_requeue_counts WHERE jst_date = ?), 0) END AS count FROM schema_migrations WHERE name = 'cron-agent-job-evidence'", {day.start, day.date});
	}
	if (tx.has_table("session_events")) {
		out["hook_denials"] = tx.query("SELECT kind, count(*) AS count FROM session_events WHERE ts >= ? AND ts < ? AND (kind = 'harness.task_branch.repeated_denial' "
			"OR (kind = 'push_hook_decision' AND json_valid(payload) AND json_extract(payload, '$.allowed') = 0)) GROUP BY kind ORDER BY count DESC, kind", {day.start / 1000, day.end / 1000});
	}
	return out;
}

} // namespace concordia::cron
