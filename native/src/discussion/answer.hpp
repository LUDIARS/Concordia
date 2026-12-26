// Domain: team-discussion-conversation
// 質問への返事の組み立て (TS 版 src/team-discussion-conversation/{answer-settings,answer-policy,answer-references,answer-prompts,
// answer-notion-search}.ts のうち純関数。計画の決定 71、P9-11)。資料に載っている引用だけを通し、2000 文字に収める。
// Thread-safety: 関数だけ
#pragma once
#include "discussion/policy.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::discussion {

//discord_config の鍵。チーム ID → まとめのページと参照元
inline constexpr const char* kNotionPagesKey = "team_discussion_notion_pages";
inline constexpr const char* kSummaryTitle = "AIまとめ(企画案・提案・仕様)";

struct Sources {
	std::string summary_page_id;
	std::vector<std::string> root_page_ids;	//Notion で探してよいルート
	std::vector<std::string> local_notion_root_page_ids;	//手元のキャッシュで探してよいルート
	bool include_knowledge_flow = false;
	bool operator==(const Sources&) const = default;
};
//32 桁の 16 進 (ハイフン付きも可) を小文字・区切り無しにする
std::optional<std::string> notion_page_id(std::string_view value);
//設定が壊れていれば投げる。チームの設定が無ければ nullopt。設定そのものが無ければ TS 版と同じ初期の対応
std::optional<Sources> sources_for_team(const std::optional<std::string>& setting, const std::string& team_id);

struct Material {
	std::string page_id;	//手元の資料は cache: で始まる
	std::string title;
	std::string text;
	std::optional<std::string> url;
};
std::string answer_prompt(const std::string& text, const std::vector<Material>& material, Audience audience);
Json answer_schema();

struct Answer {
	enum class Kind { none, invalid, reply } kind = Kind::invalid;
	std::string content;
};
Answer compose_answer(const std::string& output, const std::vector<Material>& material, Audience audience);

//題がまとめのページか (全角と空白の揺れを畳む)
bool is_summary_title(const std::string& title);
//見出しの下の節。無ければ nullopt
std::optional<std::string> summary_section(const std::string& markdown);

//Notion で見つけた記事。ancestor_ids は Notion が返した祖先だけを入れる
struct FoundArticle {
	std::string id;
	std::string title;
	std::string text;
	std::vector<std::string> ancestor_ids;
};
//ルートの子孫だけを残し、最大 3 件・本文 12000 字に切る
std::vector<Material> accept_articles(const std::vector<FoundArticle>& articles, const std::vector<std::string>& root_page_ids);

} // namespace concordia::discussion
