// Domain: knowledge-search
// ナレッジ検索の手順 (TS 版 src/knowledge-search/{search-use-case,tagger,trial,runtime}.ts。計画の決定 71、P9-13)
//   - 要求を保存 → 受付の返信 → 検索 → (0 件なら終わり) → 生成 → まとめの投稿と HTML の添付
//   - 同じ要求 (Slack の送り直し) は何もしない。返信の失敗は記録するだけで、送り直さない
//   - AI は ai::Caller の sonnet (回答) と haiku (タグ付け)。使えないときは理由と見つかった資料を返す
//   - 「セッションを起動して試す」は連合のタスク台帳に積む。Cc はセッションを起こさない
// Thread-safety: thread-safe。search は AI の応答まで待つ
#pragma once
#include "ai/caller.hpp"
#include "knowledge_search/answer.hpp"
#include "knowledge_search/store.hpp"

#include <atomic>
#include <functional>
#include <optional>
#include <string>

namespace concordia::knowledge_search {

//返信先
struct ReplyPort {
	std::function<void(const std::string& text, std::optional<std::int64_t> trial_request_id)> post;	//失敗は投げる
	std::function<void(const std::string& filename, const std::string& html, const std::string& comment)> attach_html;	//失敗は投げる
};

struct SearchInput {
	std::string request_key;
	std::string channel;
	std::optional<std::string> thread;
	std::optional<std::string> user_id;
	Command command;
};
struct SearchOutcome {
	std::string state;	//duplicate・usage・no_hits・answered・failed
	std::string text;	//最後の返信
};

struct ServicePorts {
	std::function<ai::Reply(const ai::Request&)> ask;
	std::function<std::string(const std::string&)> escape;	//検索語・題などを返信に入れるときの整え
	std::function<std::string(const std::string& prompt)> submit_trial;	//台帳へ積み、仕事の番号を返す。失敗は投げる
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
};

class Service {
public:
	Service(org::Store& store, ServicePorts ports) : store_(store), ports_(std::move(ports)) {}

	SearchOutcome search(const SearchInput& input, const ReplyPort& reply);
	//タグの無い文書に 3 件まで付ける。付けた数
	int tag_next();
	//押した人に見せる文
	std::string trial(std::int64_t request_id, bool authorized);

private:
	[[nodiscard]] std::int64_t now_sec() const { return ports_.now_ms() / 1000; }

	org::Store& store_;
	ServicePorts ports_;
	std::atomic<bool> tagging_{false};
	std::atomic<bool> tagging_paused_{false};	//AI が使えないことを知らせ済み
};

} // namespace concordia::knowledge_search
