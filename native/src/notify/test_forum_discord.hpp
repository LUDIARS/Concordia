// Domain: chat-platforms
// 審査の掲示の Discord 側 (TS 版 src/discord/test-forum-discord.ts の createTestForumDiscordAdapter のうち作成・編集・状態の知らせ・
// マージの知らせ・閉じる・操作面を外す、src/discord/thread-archive.ts、src/discord/test-forum-purge.ts の写し、P7i)。
// discord.js の代わりに REST (notify::DiscordRest) を使う。Forum は作らない (discord_config の test_forum_id を読むだけ。タグも作らない)。
//   - 投稿・知らせは allowed_mentions {parse: []} (PR の題・説明は外から来る文なので、@everyone が混ざっても誰にも飛ばない)
//   - 閉じた (archive した) スレッドに書くときは開けてから書き、書き終えたら閉じ直す
//   - Unknown Channel (10003) は消えたスレッドとして扱う。それ以外の失敗は投げ、同期が次の周期にやり直す
// TS 版との違い: 監査ログの理由 (X-Audit-Log-Reason) は付けない。Forum の情報は Gateway の cache ではなく REST で毎回読む
// (読めないときは投げる)。スターターの投稿の書き換えは「消えている (10008)」だけを飛ばす。
// P7j (決定 46): 審査レポートの配送 (review_report_thread)・操作面 (マージのボタンだけ)・状態の知らせのマージのボタン・操作の知らせ。
#pragma once
#include "notify/discord_rest.hpp"
#include "notify/review_report_receipts.hpp"
#include "notify/review_report_thread.hpp"
#include "notify/test_forum_merge.hpp"
#include "notify/test_forum.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::notify {

inline constexpr int kChannelGuildText = 0;
inline constexpr int kChannelPublicThread = 11;
inline constexpr int kChannelPrivateThread = 12;
inline constexpr int kChannelGuildForum = 15;

struct ForumChannelInfo {
	std::string id;
	int type = 0;
	std::string name;
	bool archived = false;
	std::vector<std::string> applied_tags;
	std::vector<ForumTag> available_tags;	//Forum のとき
};

//Discord の口 (REST か、試験の偽物)。失敗は投げる
struct ForumPort {
	//チャンネルを読む。Unknown Channel (消えた) は nullopt
	std::function<std::optional<ForumChannelInfo>(const std::string& id)> fetch_channel;
	std::function<void(const std::string& id, bool archived)> set_archived;
	std::function<void(const std::string& id, const std::string& name)> set_name;
	std::function<void(const std::string& id, const std::vector<std::string>& tags)> set_applied_tags;
	//スレッドの最初の投稿を書き換える。投稿が消えていれば false
	std::function<bool(const std::string& thread_id, const std::string& content)> edit_starter;
	//メンションしない投稿。投稿の ID
	std::function<std::string(const std::string& thread_id, const std::string& content)> send;
	//投稿の本文を書き換え、部品 (ボタン) を外す
	std::function<void(const std::string& thread_id, const std::string& message_id, const std::string& content)> clear_components;
	//Forum に投稿を立てる。スレッドの ID
	std::function<std::string(const std::string& forum_id, const std::string& name, const std::string& content,
		const std::optional<std::vector<std::string>>& applied_tags)>
		create_thread;
	std::function<void(const std::string& id)> delete_channel;
	//---- P7j ----
	//部品 (ボタン) 付きのメンションしない投稿。投稿の ID
	std::function<std::string(const std::string& thread_id, const std::string& content, const lapilli::Json& components)> send_with_components;
	//投稿の本文と部品を書き換える
	std::function<void(const std::string& thread_id, const std::string& message_id, const std::string& content, const lapilli::Json& components)>
		edit_message;
	//審査レポートを届けるスレッドの口
	std::function<ReportThreadPort(const std::string& thread_id)> report_thread;
};

//REST の口 (ID は snowflake の形でなければ送らずに投げる)
ForumPort rest_forum_port(const DiscordRest& rest);

//TS 版 createTestForumDiscordAdapter (forum_id は discord_config の test_forum_id)
//receipts が無ければレポートは送らずに投げる (重複を防げないまま送らない。TS 版と同じ)
TestForumAdapter test_forum_discord_adapter(ForumPort port, std::string forum_id, ReviewReportReceiptRepository* receipts = nullptr,
	std::function<std::int64_t()> now_ms = {});
//マージの操作と同期が使うスレッドへの知らせと操作面の書き直し (TS 版 createTestForumSurfaceUi)
TestForumSurfaceUi test_forum_surface_ui(ForumPort port);

struct TestForumPurgeResult {
	int deleted = 0;
	int missing = 0;
	int failed = 0;
};

//TS 版 purgeClosedTestThreads (閉じた投稿のスレッドを消す。記録は書き換えない。消えていたものは missing)
TestForumPurgeResult purge_closed_test_threads(const ForumPort& port, TestSurfaceRepository& surfaces,
	const std::function<void(const std::string&)>& info, const std::function<void(const std::string&)>& warn);

} // namespace concordia::notify
