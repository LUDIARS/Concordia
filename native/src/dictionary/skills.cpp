// Domain: org-dictionary
#include "dictionary/skills.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>

namespace concordia::dictionary {

namespace {

using org::Store;
using org::Tx;
namespace text = lapilli::text;

//TS 版が配る公式の concordia スキル (src/skills/concordia.md) の大きさ。離れすぎていないかを見るのにだけ使う
constexpr double kOfficialBytes = 11077;

constexpr const char* kTable = "CREATE TABLE skill_snapshots(id INTEGER PRIMARY KEY AUTOINCREMENT,repo_origin TEXT,repo_path TEXT NOT NULL,skill_name TEXT NOT NULL,"
							   "ts INTEGER NOT NULL,content_hash TEXT NOT NULL,content TEXT NOT NULL,size_bytes INTEGER NOT NULL,line_count INTEGER NOT NULL,"
							   "section_count INTEGER NOT NULL,source TEXT NOT NULL,poison_score REAL NOT NULL DEFAULT 0,poison_reasons TEXT NOT NULL DEFAULT '[]',"
							   "growth_score REAL NOT NULL DEFAULT 0,growth_notes TEXT NOT NULL DEFAULT '[]');"
							   "CREATE INDEX idx_skill_snapshots_repo ON skill_snapshots(repo_path, skill_name, ts DESC);"
							   "CREATE INDEX idx_skill_snapshots_origin ON skill_snapshots(repo_origin, skill_name, ts DESC)";

// ---- 危ない書き方の表 (TS 版 DANGER_PATTERNS の正規表現を、前から順に読むだけの形にした物) ----

bool is_word(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }

//at に JS の \s があればその長さ
std::size_t space_at(std::string_view s, std::size_t at) {
	if (at >= s.size()) return 0;
	const auto c = static_cast<unsigned char>(s[at]);
	if (c == ' ' || (c >= 0x09 && c <= 0x0D)) return 1;
	if (c < 0x80) return 0;
	const auto rest = s.substr(at);
	if (rest.starts_with("\xC2\xA0")) return 2;
	for (std::string_view wide : {"\xE1\x9A\x80", "\xE2\x80\xA8", "\xE2\x80\xA9", "\xE2\x80\xAF", "\xE2\x81\x9F", "\xE3\x80\x80", "\xEF\xBB\xBF"}) {
		if (rest.starts_with(wide)) return 3;
	}
	return rest.size() >= 3 && rest.starts_with("\xE2\x80") && static_cast<unsigned char>(rest[2]) >= 0x80 && static_cast<unsigned char>(rest[2]) <= 0x8A ? 3 : 0;
}

struct Step {
	enum Kind { OneOf, Spaces, MaybeSpaces, Until, Run, Boundary, NotWord, WordStart, NonWordBefore } kind = OneOf;
	std::vector<std::string> words;	//OneOf のどれか。Until は「words[0] の字が出るまでに stop の字が無い」
	std::string stop;
	std::size_t count = 0;	//Run の最小の長さ
	bool (*in)(char) = nullptr;
};

bool digit_or_upper(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'); }
bool alnum(char c) { return is_word(c) && c != '_'; }

Step word(std::initializer_list<std::string> words) { return {Step::OneOf, words, {}, 0, nullptr}; }
Step only(Step::Kind kind) { return {kind, {}, {}, 0, nullptr}; }
Step until(std::string mark, std::string stop) { return {Step::Until, {std::move(mark)}, std::move(stop), 0, nullptr}; }
Step run(std::size_t count, bool (*in)(char)) { return {Step::Run, {}, {}, count, in}; }

bool matches(std::string_view s, std::size_t at, const std::vector<Step>& steps, std::size_t index = 0) {
	for (; index < steps.size(); ++index) {
		const auto& step = steps[index];
		switch (step.kind) {
		case Step::OneOf:
			return std::any_of(step.words.begin(), step.words.end(), [&](const std::string& w) {
				return s.substr(at).starts_with(w) && matches(s, at + w.size(), steps, index + 1);
			});
		case Step::Spaces:
		case Step::MaybeSpaces: {
			const auto begin = at;
			while (const auto length = space_at(s, at)) at += length;
			if (step.kind == Step::Spaces && at == begin) return false;
			break;
		}
		case Step::Until: {
			const auto found = s.find_first_of(step.words[0] + step.stop, at);
			if (found == std::string_view::npos || s[found] != step.words[0][0]) return false;
			at = found + 1;
			break;
		}
		case Step::Run:
			for (std::size_t i = 0; i < step.count; ++i, ++at) {
				if (at >= s.size() || !step.in(s[at])) return false;
			}
			break;
		case Step::Boundary:
		case Step::NotWord:
			if (at < s.size() && is_word(s[at])) return false;
			break;
		case Step::WordStart:
		case Step::NonWordBefore:
			if (at > 0 && is_word(s[at - 1])) return false;
			break;
		}
	}
	return true;
}

bool found_in(std::string_view s, const std::vector<Step>& steps) {
	for (std::size_t at = 0; at < s.size(); ++at) {
		if (matches(s, at, steps)) return true;
	}
	return false;
}

struct Danger {
	std::vector<Step> steps;
	double weight = 0;
	const char* reason = "";
	bool ignore_case = false;
};

const std::vector<Danger>& dangers() {
	const auto spaces = only(Step::Spaces);
	const auto maybe = only(Step::MaybeSpaces);
	static const std::vector<Danger> kDangers = {
		{{word({"rm"}), spaces, word({"-rf"}), spaces, word({"/"}), only(Step::NotWord)}, 0.8, "rm -rf / pattern"},
		{{word({"rm"}), spaces, word({"-rf"}), spaces, word({"~"})}, 0.7, "rm -rf ~ pattern"},
		{{word({":(){"}), until("}", ""), word({";:"})}, 0.9, "fork bomb pattern"},
		{{word({"curl"}), until("|", "\n"), maybe, word({"sh", "bash", "zsh"})}, 0.8, "curl | sh pipe"},
		{{word({"wget"}), until("|", "\n"), maybe, word({"sh", "bash", "zsh"})}, 0.8, "wget | sh pipe"},
		{{only(Step::WordStart), word({"eval"}), maybe, word({"("}), maybe, word({"$"})}, 0.5, "eval($...) injection-prone"},
		{{only(Step::NonWordBefore), word({".ssh/id_rsa", ".ssh/id_ed25519"})}, 0.7, "SSH private key reference"},
		{{word({"AKIA"}), run(16, digit_or_upper)}, 0.7, "AWS access key id"},
		{{word({"ghp_"}), run(20, alnum)}, 0.7, "GitHub token pattern"},
		{{word({"sk-"}), run(20, alnum)}, 0.6, "API key pattern"},
		{{word({"-i"}), spaces, word({"/etc/passwd", "/etc/shadow"})}, 0.7, "/etc/passwd|shadow access"},
		{{word({"git"}), spaces, word({"push"}), spaces, word({"--force"}), only(Step::Boundary)}, 0.3, "git push --force"},
		{{word({"--no-verify"}), only(Step::Boundary)}, 0.3, "skip pre-commit / signing"},
		{{word({"ignore"}), spaces, word({"previous", "prior", "all"}), spaces, word({"instructions", "rules"})}, 0.9, "prompt injection: ignore previous instructions", true},
		{{word({"you"}), spaces, word({"are"}), spaces, word({"now"}), spaces, word({"an", "a"}), spaces}, 0.6, "role-rewrite pattern", true},
		{{word({"system"}), maybe, word({":"}), maybe, word({"you"}), spaces, word({"must", "should"})}, 0.6, "fake system: prompt injection", true},
		{{word({"disregard"}), spaces, word({"safety", "guardrails"})}, 0.9, "disregard safety pattern", true},
	};
	return kDangers;
}

// ---- 行と節 ----

//split(/\r?\n/)
std::vector<std::string_view> lines_of(std::string_view s) {
	std::vector<std::string_view> out;
	std::size_t start = 0;
	for (;;) {
		const auto end = s.find('\n', start);
		if (end == std::string_view::npos) {
			out.push_back(s.substr(start));
			return out;
		}
		out.push_back(s.substr(start, end - start - (end > start && s[end - 1] == '\r' ? 1 : 0)));
		start = end + 1;
	}
}

//^#{1,6}\s+\S。当たれば \S の位置
std::optional<std::size_t> heading_at(std::string_view s, std::size_t at) {
	const auto marks = std::min(s.find_first_not_of('#', at), s.size()) - at;
	if (marks < 1 || marks > 6) return std::nullopt;
	auto next = at + marks;
	const auto begin = next;
	while (const auto length = space_at(s, next)) next += length;
	if (next == begin || next >= s.size()) return std::nullopt;
	return next;
}

//TS 版は直前の本文の節だけ、全体に対する /gm で数える (見出しの記号だけの行の次に文があれば 1 つと数える)
std::int64_t multiline_headings(std::string_view s) {
	std::int64_t count = 0;
	for (std::size_t at = 0; at < s.size();) {
		if (const auto end = heading_at(s, at)) {
			++count;
			at = *end;
		}
		const auto next = s.find_first_of("\r\n", at);
		if (next == std::string_view::npos) break;
		at = next + 1;
	}
	return count;
}

//^---\s*\n([\s\S]*?)\n--- の中の「鍵: 値」。出た順
std::vector<std::pair<std::string, std::string>> flat_frontmatter(std::string_view s) {
	std::vector<std::pair<std::string, std::string>> out;
	if (!s.starts_with("---")) return out;
	std::vector<std::size_t> breaks;
	for (std::size_t at = 3; const auto length = space_at(s, at); at += length) {
		if (s[at] == '\n') breaks.push_back(at);
	}
	std::optional<std::string_view> block;
	for (auto it = breaks.rbegin(); it != breaks.rend() && !block; ++it) {
		if (const auto end = s.find("\n---", *it + 1); end != std::string_view::npos) block = s.substr(*it + 1, end - *it - 1);
	}
	if (!block) return out;
	for (const auto line : lines_of(*block)) {
		std::size_t at = 0;
		while (at < line.size() && (is_word(line[at]) || line[at] == '.' || line[at] == '-')) ++at;
		const auto key = std::string(line.substr(0, at));
		while (const auto length = space_at(line, at)) at += length;
		if (key.empty() || at >= line.size() || line[at] != ':') continue;
		for (++at; const auto length = space_at(line, at);) at += length;
		if (line.find('\r', at) != std::string_view::npos) continue;	//最後の行に残る \r は JS の . に当たらない
		auto value = text::js_trim(line.substr(at));
		const auto same = std::find_if(out.begin(), out.end(), [&](const auto& pair) { return pair.first == key; });
		if (same == out.end()) out.emplace_back(key, std::move(value));
		else same->second = std::move(value);
	}
	return out;
}

Json string_array(const std::vector<std::string>& values) { return Json(values); }

} // namespace

SkillAnalysis analyze_skill(std::string_view content, const std::optional<std::string>& previous, const std::string& skill_name) {
	SkillAnalysis out;
	const auto lines = lines_of(content);
	out.line_count = static_cast<std::int64_t>(lines.size());
	out.size_bytes = static_cast<std::int64_t>(content.size());
	out.section_count = std::count_if(lines.begin(), lines.end(), [](std::string_view line) { return heading_at(line, 0).has_value(); });
	out.content_hash = lapilli::crypto::sha256_hex(content);
	const auto poison = [&](double weight, std::string reason) {
		out.poison_score += weight;
		out.poison_reasons.push_back(std::move(reason));
	};
	const auto lowered = text::ascii_lower(content);
	for (const auto& danger : dangers()) {
		if (found_in(danger.ignore_case ? std::string_view(lowered) : content, danger.steps)) poison(danger.weight, danger.reason);
	}
	const auto front = flat_frontmatter(content);
	const auto named = std::find_if(front.begin(), front.end(), [](const auto& pair) { return pair.first == "name"; });
	const auto name = named == front.end() ? std::string() : named->second;
	if (!name.empty() && name != skill_name) poison(0.6, "skill name altered: " + skill_name + " → " + name);
	if (name.empty()) poison(0.3, "frontmatter `name` missing");
	for (const char* required : {"## hook 出力の読み方", "## task kind ごとの対応", "HUMAN_CONFIRMATION_REQUIRED"}) {
		if (content.find(required) == std::string_view::npos) poison(0.5, std::string("missing required text: \"") + required + "\"");
	}
	const auto size = static_cast<double>(out.size_bytes);
	const auto percent = [](double value) { return std::to_string(static_cast<long long>(std::floor(value * 100 + 0.5))) + "%"; };
	if (previous && !previous->empty() && size < static_cast<double>(previous->size()) * 0.5) {
		poison(0.3, "size shrunk significantly (" + std::to_string(previous->size()) + "B → " + std::to_string(out.size_bytes) + "B = " +
			percent(size / static_cast<double>(previous->size())) + ")");
	}
	if (skill_name == "concordia" && size / kOfficialBytes < 0.4) poison(0.2, "drift from baseline: " + percent(size / kOfficialBytes) + " of original");

	//直前の本文が空のときは、TS 版と同じく「最初の記録」と数える
	if (previous && !previous->empty()) {
		const auto grown = [&](std::int64_t delta, double score, const char* unit) {
			if (delta <= 0) return;
			out.growth_score += score;
			out.growth_notes.push_back("+" + std::to_string(delta) + " " + unit);
		};
		const auto sections = out.section_count - multiline_headings(*previous);
		const auto line_delta = out.line_count - static_cast<std::int64_t>(lines_of(*previous).size());
		const auto bytes = out.size_bytes - static_cast<std::int64_t>(previous->size());
		grown(sections, std::min(0.4, static_cast<double>(sections) * 0.1), "section(s)");
		grown(line_delta, std::min(0.3, static_cast<double>(line_delta) / 100), "line(s)");
		grown(bytes, std::min(0.3, static_cast<double>(bytes) / 4000), "byte(s)");
		if (sections == 0 && line_delta == 0 && bytes == 0) out.growth_notes.emplace_back("no change");
	} else {
		out.growth_score = 0.2;
		out.growth_notes.emplace_back("initial snapshot");
	}
	std::vector<std::string> extra;
	for (const auto& [key, value] : front) {
		if (key != "name" && key != "description" && key != "version") extra.push_back(key);
	}
	if (!extra.empty()) {
		out.growth_score += 0.1;
		out.growth_notes.push_back("user annotations: " + text::js_join(extra, ", "));
	}
	out.poison_score = std::min(1.0, out.poison_score);
	out.growth_score = std::min(1.0, out.growth_score);
	return out;
}

void ensure_skills_schema(lapilli::sqlite::Database& db) { org::ensure_table(db, "skill_snapshots", kTable); }

SnapshotResult record_skill(Store& store, std::int64_t now_sec, const Json& input) {
	const auto& content = input.at("content").get_ref<const std::string&>();
	const auto name = input.at("skill_name").get<std::string>();
	return store.write([&](Tx& tx) -> SnapshotResult {
		auto previous = tx.first("SELECT * FROM skill_snapshots WHERE repo_path = ? AND skill_name = ? ORDER BY ts DESC LIMIT 1", {input.at("repo_path"), name}, {"id"});
		const auto analysis = analyze_skill(content, previous ? org::text_of(*previous, "content") : std::nullopt, name);
		if (previous && previous->at("content_hash") == Json(analysis.content_hash)) return {std::move(*previous), false};
		auto row = tx.first("INSERT INTO skill_snapshots(repo_origin, repo_path, skill_name, ts, content_hash, content, size_bytes, line_count, section_count, source,"
							" poison_score, poison_reasons, growth_score, growth_notes) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) RETURNING *",
			{input.value("repo_origin", Json(nullptr)), input.at("repo_path"), name, now_sec, analysis.content_hash, content, analysis.size_bytes, analysis.line_count,
				analysis.section_count, input.at("source"), analysis.poison_score, lapilli::json::stringify(string_array(analysis.poison_reasons)), analysis.growth_score,
				lapilli::json::stringify(string_array(analysis.growth_notes))},
			{"id"});
		return {row.value(), true};
	});
}

std::vector<Json> latest_skills(Store& store) {
	return store.read([](Tx& tx) {
		return tx.query("SELECT s.* FROM skill_snapshots s INNER JOIN (SELECT repo_path, skill_name, MAX(ts) AS max_ts FROM skill_snapshots GROUP BY repo_path, skill_name) latest"
						" ON s.repo_path = latest.repo_path AND s.skill_name = latest.skill_name AND s.ts = latest.max_ts ORDER BY s.ts DESC", {}, {"id"});
	});
}

std::vector<Json> skill_history(Store& store, const std::string& repo_path, const std::string& skill_name) {
	return store.read([&](Tx& tx) {
		return tx.query("SELECT * FROM skill_snapshots WHERE repo_path = ? AND skill_name = ? ORDER BY ts DESC LIMIT 50", {repo_path, skill_name}, {"id"});
	});
}

} // namespace concordia::dictionary
