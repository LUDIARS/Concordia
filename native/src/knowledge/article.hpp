// Domain: knowledge-flow
// ナレッジフローの記事の受付と評価の判断 (TS 版 src/knowledge-flow/{slack-article,watched-channels,notion-article-source,article-analysis}.ts のうち
// 純関数と、段の指示文 src/delegation/knowledge-article-templates.ts。計画の決定 71、P9-13)
//   - 評価は AI が行い、ここでは引用が記事の原文と資料の本文に実際にあるか、試算の数字が引用にあるかを確かめて採否を絞る
//   - 記事と資料の文は JSON の文字列にして渡し、中の指示には従わせない
// Thread-safety: 関数だけ
#pragma once

#include "thinking/desk.hpp"

#include <lapilli/json.hpp>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace concordia::knowledge {

using lapilli::json::Json;

//記事または裏付けの資料の本文
struct Page {
	std::string url;
	std::string title;
	std::string text;
	std::string hash;	//本文の sha256
	std::string fetched_at;
};
Page to_page(std::string url, std::string title, std::string text, std::string fetched_at);
//題が空なら本文の 1 行目を題にする
Page titled_page(const std::string& url, const std::string& title, std::string text, std::string fetched_at);
Json page_json(const Page& page);
Page read_page_json(const Json& value);

//Slack の message の形。Discord の投稿もこの形にして渡す
struct Submission {
	std::string ts;
	std::string thread;
	std::vector<std::string> urls;
};
//人の投稿・編集の中の記事 URL。編集は前の文に無かった分だけ。受け付けない投稿なら nullopt
std::optional<Submission> article_submission(const Json& event, const std::optional<std::string>& bot_user);
std::vector<std::string> article_links(const std::string& text);

struct WatchTarget {
	std::string platform;	//slack・discord
	std::string team;
	std::string channel;
	bool operator==(const WatchTarget&) const = default;
};
std::optional<WatchTarget> parse_watch_target(const std::string& input);
//「ナレッジ監視 登録|解除 [リンク]」。違えば nullopt
struct WatchCommand {
	bool add = false;
	std::optional<std::string> link;
};
std::optional<WatchCommand> parse_watch_command(const std::string& content);
//形が違っても「ナレッジ監視 登録|解除」で始まる投稿 (ほかの受付へ回さない)
bool is_watch_command(const std::string& content);

//Notion のページの URL なら、そのページの ID
std::optional<std::string> notion_page_of(const std::string& url);
bool is_x_url(const std::string& url);

//比べる記事を選ぶための語 (英数字 2 字以上・漢字 2〜5 字・カタカナ 2 字以上)
std::vector<std::string> comparison_terms(const std::string& text);

//評価の形。違えば nullopt
std::optional<Json> parse_evaluation(const Json& value);
//引用を照らし、足りなければ保留にする。measurements は確かめられた試算だけになり、benefit と breakEven が付く
Json verify_evaluation(Json evaluation, const Page& article, const std::vector<Page>& sources);
//report は {evaluation, evidence, unavailable}
std::string render_report(std::int64_t id, const std::string& title, const Json& report);

//裏付けの調べの方向。この順に 1 つずつ行う
inline constexpr const char* kResearchDirections[] = {"主張を支持する独立資料", "反例・成立条件を限定する資料"};

struct Research {
	std::string notes;
	std::vector<Page> sources;	//8 件まで
	std::vector<std::string> unavailable;	//挙がったが、取得した本文で確かめられなかった資料
};
thinking::Work research_request(const Page& article, const std::string& direction);
//AI の答えのうち、AI が Web 取得で実際に読んだ本文にある行だけを資料として残す。形が違えば nullopt
std::optional<Research> parse_research(const Json& value, const std::vector<thinking::FetchedPage>& pages, const std::string& fetched_at);
Json research_json(const Research& research);
Research read_research_json(const Json& value);

//input は {article, sources, unavailable, previous, research}
thinking::Work evaluation_request(const Json& input);
//評価基準 (skills/knowledge-article-evaluation/SKILL.md の本文と同じ)
const char* evaluation_rubric();

} // namespace concordia::knowledge
