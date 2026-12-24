// Domain: auto-loop
// オートループの Discord の面 (TS 版 src/discord/auto-loop.ts の写し)。
//   - /auto-loop: プロジェクト・カテゴリ・突撃の切り替え。持ち主だけ (session_control)
//   - 実装済みの判定と、4:00 (日本時間) で締めた日の日報を報告チャンネル (houkoku_channel_id) へ 1 度ずつ送る
// 写さない物: 質問カードと、その回答 (管制の判断カードにした)、回帰テストの行。
// Thread-safety: deliver は 1 本の糸から。文の組み立ては純関数。
#pragma once
#include "auto_loop/status.hpp"
#include "auto_loop/store.hpp"
#include "notify/discord_interactions.hpp"
#include "notify/discord_rest.hpp"
#include "projects/registry.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::auto_loop {

std::string phase_label(const std::string& phase);
std::string report_text(const std::vector<ReportLine>& lines);

struct CommandDeps {
	Store* store = nullptr;
	const projects::ProjectCodesRepository* projects = nullptr;
	std::function<std::vector<std::string>()> list_categories;
	std::function<bool()> effective;	//いま渡せるか
	std::function<bool(const std::string& user_id)> allowed;
};
notify::SlashCommand command(CommandDeps deps);

class Reporter {
public:
	struct Deps {
		const notify::DiscordRest* rest = nullptr;
		std::function<std::optional<std::string>()> channel_id;
		std::function<void(const std::string&)> log;
	};
	Reporter(Store& store, Deps deps) : store_(store), deps_(std::move(deps)) {}
	//まだ送っていない実装済みの判定と日報を送る。前の送信の結果が分からなければ、投稿の履歴と照らしてから送り直す
	void deliver();

private:
	enum class Found { Yes, No, Unknown };
	struct Search {
		Found found = Found::Unknown;
		std::string message_id;
	};
	void send_once(const std::string& key, const std::string& marker, const std::function<std::optional<std::string>(const std::string& channel_id)>& send);
	Search search(const std::string& channel_id, std::int64_t started_at, const std::string& marker);
	std::optional<std::string> post(const std::string& channel_id, const std::string& key, const std::string& content, const std::optional<std::string>& file_name, const std::string& file) const;

	Store& store_;
	Deps deps_;
	std::optional<std::string> bot_id_;
};

} // namespace concordia::auto_loop
