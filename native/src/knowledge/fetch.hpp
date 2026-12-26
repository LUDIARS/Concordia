// Domain: knowledge-flow
// 記事の本文を Cc が直接読む (TS 版は CLI のセッションに委託していた。計画の決定 71、P9-13)
//   - 公開のページは discussion/link_reader (公開の番地だけ・転送ごとに確かめる)、Notion は読む専用の連携トークン
//   - X (旧 Twitter) の投稿は xAI の鍵が要るので、今は読めないと答える。読む口 (read_x_post) だけ空けてある
// Thread-safety: 関数だけ
#pragma once
#include "discussion/link_reader.hpp"
#include "discussion/notion.hpp"
#include "knowledge/worker.hpp"

#include <functional>
#include <string>

namespace concordia::knowledge {

inline constexpr const char* kNotionTokenEnv = "CC_NOTION_TOKEN_KNOWLEDGE_FLOW";

struct FetchPorts {
	discussion::LinkPorts link;
	discussion::NotionReader* notion = nullptr;	//無ければ Notion の記事は保留になる
	std::function<Fetched(const std::string& url)> read_x_post;	//無ければ X の記事は保留になる
	std::function<std::string()> now_iso;
};
//公開のページを読むときの上限 (議論のリンクより大きい)
void widen_limits(discussion::LinkPorts& link);
Fetched fetch_article(const std::string& url, const FetchPorts& ports);

} // namespace concordia::knowledge
