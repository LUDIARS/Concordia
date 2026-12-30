// Domain: team-discussion-conversation
// 議論の返事に使う Notion の資料を、Notion の REST で読む (計画の決定 71、P9-11)。
// TS 版 (answer-notion.ts・answer-notion-search.ts・src/rules/notion-source-mcp.ts) は claude.ai のコネクタを AI に使わせていた。
// C++ 版は AI に道具を渡さず、読む専用の連携トークンで Cc が直接読む。
//   - 読むのは、設定したまとめのページとその子、設定したルートの子孫だけ。探して見つけたページは、親をたどってルートに着いた物だけ本文を読む
//   - 別の場所の写し (同期ブロックの写し)・ほかのページへのリンクはたどらない。人の名前のメンションは本文に入れない
//   - 要求の間は 334 ms あける。まとめ・検索それぞれ 45 秒と要求の数で打ち切る
// トークンはヘッダーにだけ載せ、ログ・例外の文言には出さない。
// Thread-safety: thread-safe (要求は 1 つずつ順に送る)
#pragma once
#include "discussion/answer.hpp"

#include <lapilli/http/client.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::discussion {

//議論の返事に使う連携トークン (既存の CC_NOTION_TOKEN_<KEY> と同じ付け方)
inline constexpr const char* kNotionTokenEnv = "CC_NOTION_TOKEN_TEAM_DISCUSSION";

class NotionError : public std::runtime_error {
public:
	explicit NotionError(const std::string& what, int status_code = 0) : std::runtime_error(what), status(status_code) {}
	int status;	//応答の状態。届かなければ 0
};

struct NotionDeps {
	std::string token;
	std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)> fetch;
	std::function<std::int64_t()> now_ms;	//単調な時計
	std::function<void(std::chrono::milliseconds)> sleep;
	const std::atomic<bool>* cancel = nullptr;
	std::string api = "https://api.notion.com/v1/";	//試験だけが替える
};

class NotionReader {
public:
	explicit NotionReader(NotionDeps deps) : deps_(std::move(deps)) {}

	//まとめ (ページそのもの・その中の節・子ページのどれか) と、ルートの下の関係する記事。読めなければ投げる
	std::vector<Material> read(const Sources& sources, const std::string& question, const std::function<bool()>& still_eligible);
	//1 ページだけを読む (ナレッジフローの記事)。連携トークンに共有されていなければ投げる
	Material read_article(const std::string& page_id);

private:
	struct Child {
		std::string id;
		std::string title;
	};
	struct Page {
		std::string id;
		std::string title;
		std::string url;
		std::string text;	//見出しの階層を残した本文
		std::vector<Child> children;	//子ページ
		std::vector<std::string> databases;	//子データベース。行は要るときに読む
	};
	struct Budget {
		std::int64_t deadline = 0;
		int requests = 0;
	};

	Json call(Budget& budget, const char* method, const std::string& path, const std::optional<Json>& body = std::nullopt);
	//続きのある一覧を max 件まで。body があれば POST
	std::vector<Json> list(Budget& budget, const std::string& path, std::optional<Json> body, std::size_t max);
	std::optional<Json> find(Budget& budget, const char* collection, const std::string& id);	//共有されていない・無いなら nullopt
	Page read_page(Budget& budget, const std::string& id);
	void read_blocks(Budget& budget, const std::string& block_id, int depth, Page& page);
	void add_rows(Budget& budget, const std::string& database_id, std::vector<Child>& out);
	void add_children(Budget& budget, const std::string& root_id, std::vector<Child>& out);
	Material read_summary(const std::string& id);
	std::vector<Material> search(const std::string& question, const std::vector<std::string>& roots);
	//親をたどる。ルートに着いたら、通った ID
	std::optional<std::vector<std::string>> ancestors(Budget& budget, const Json& object, const std::vector<std::string>& roots, std::map<std::string, std::optional<Json>>& known);

	NotionDeps deps_;
	std::mutex mutex_;
	std::int64_t last_request_ = -1'000'000;
};

//rich_text の並びを文にする。人のメンションは落とす
std::string plain_text(const Json* rich_text);
//1 つの block を Markdown の 1 行にする。文を持たない block は空
std::string block_markdown(const Json& block);
//問いから Notion の検索に掛ける語 (英数字の語と、漢字・カタカナの並び。長い順に最大 max 個)
std::vector<std::string> search_words(const std::string& question, std::size_t max);

} // namespace concordia::discussion
