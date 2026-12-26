// Domain: org-dictionary
// 組織の辞書のうちスキル (計画の決定 68・69、P9-7)。
//   解析    TS 版 src/skills/analyzer.ts。中身から危なさ (poison) と育ち (growth) の点を決まった規則で付ける
//   記録    表 skill_snapshots (TS 版 src/db/skills-repo.ts)。リポジトリごとのスキルの本文を、変わったときだけ残す
//   カタログ TS 版 src/skills/catalog.ts。<root>/.claude/{skills,commands} と ~/.claude/skills を並べる
// スキルの本文は他人が書いた文として扱う。並べて見せるだけで、書かれた指示を実行することはない。
// Thread-safety: 解析は純関数、記録は org::Store、SkillCatalog は mutex で守る
#pragma once
#include "org/store.hpp"

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::dictionary {

using lapilli::json::Json;

struct SkillAnalysis {
	double poison_score = 0;
	std::vector<std::string> poison_reasons;
	double growth_score = 0;
	std::vector<std::string> growth_notes;
	std::int64_t size_bytes = 0;
	std::int64_t line_count = 0;
	std::int64_t section_count = 0;
	std::string content_hash;
};
//previous は直前の記録の本文
SkillAnalysis analyze_skill(std::string_view content, const std::optional<std::string>& previous, const std::string& skill_name);

void ensure_skills_schema(lapilli::sqlite::Database& db);

struct SnapshotResult {
	Json row;
	bool changed = true;	//直前と同じ中身なら残さず、直前の行を返す
};
//input は検査を通った本文
SnapshotResult record_skill(org::Store& store, std::int64_t now_sec, const Json& input);
std::vector<Json> latest_skills(org::Store& store);	//(リポジトリ, 名前) ごとに最新の 1 件
std::vector<Json> skill_history(org::Store& store, const std::string& repo_path, const std::string& skill_name);	//新しい順に 50 件

struct SkillDocument {
	std::string name;
	std::string description;
	Json rwf = Json::array();	//metadata.rwf (リアクションへの割り当て)
};
//metadata.rwf を [{emoji, action, args, mode, model, cwd}] に揃える。読めない書き方なら空 (skill_bindings.cpp)
Json parse_skill_bindings(const std::string& frontmatter);
bool is_safe_skill_name(const std::string& name);	//フォルダの名前に使ってよいか
//frontmatter の name と description。無いか読めなければファイルの名前と先頭の見出し
SkillDocument parse_skill_document(std::string_view text, const std::string& fallback_name);

struct SkillRoots {
	std::string workspace;	//空なら見ない
	std::string home;
};

class SkillCatalog {
public:
	SkillCatalog(std::function<SkillRoots()> roots, std::function<std::int64_t()> now_ms) : roots_(std::move(roots)), now_ms_(std::move(now_ms)) {}
	//{skills, scanned_at, notes}。current は直近の結果 (走査しない)
	[[nodiscard]] Json current() const;
	Json refresh();
	[[nodiscard]] std::optional<Json> find(const std::string& name) const;	//skills の 1 件
	//find が返した 1 件の本文 (frontmatter を除き、24,000 字まで)。読めなければ nullopt
	[[nodiscard]] static std::optional<std::string> read_body(const Json& entry);

private:
	std::function<SkillRoots()> roots_;
	std::function<std::int64_t()> now_ms_;
	mutable std::mutex mutex_;
	Json last_ = Json{{"skills", Json::array()}, {"scanned_at", 0}, {"notes", Json::array()}};
};

} // namespace concordia::dictionary
