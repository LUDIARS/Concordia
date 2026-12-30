// Domain: team-discussion-conversation
// チームの議論の表 (TS 版 src/team-discussion-conversation/{repository,daily-repository,answer-repository,link-cache}.ts と
// src/discord/team-discussion.ts の記録の部分。計画の決定 71、P9-11)。表は TS 版と同じ形 (team_discussion_*)。
//   - 判定の範囲は (サーバー・チーム・チャンネル) ごとに 1 度だけ確保する。確保できた側だけが AI を呼ぶ
//   - 返事は元の投稿の ID ごとに 1 度だけ受け付け、送る前に送った時刻を書く。結果が分からない返事は送り直さない
// Thread-safety: thread-safe (org::Store が守る)
#pragma once
#include "discussion/evidence.hpp"
#include "org/store.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::discussion {

void ensure_discussion_schema(lapilli::sqlite::Database& db);	//teams・team_surfaces は org::ensure_schema が先に作る
std::vector<std::string> integer_columns();

//集める投稿
struct Post {
	std::string id;
	std::string channel_id;	//スレッドならスレッド
	std::string author_id;
	std::string content;
	std::int64_t created_at = 0;
	std::optional<std::int64_t> edited_at;
	Json attachments = Json::array();	//{id, name, content_type, size, kind}
	bool mentions_bot = false;
	bool human = false;	//Bot・webhook・システムの投稿でない
};

struct Candidate : Scope {
	std::string latest_id;
	std::int64_t last_post_at = 0;
	std::string current_summary;
	std::string evaluated_through;
	std::optional<std::string> previous_attempt;
	bool ready = false;	//配達待ち。偽なら判定待ち
	std::optional<std::string> delta;
	std::optional<std::string> proposed_summary;
	std::vector<std::string> receipt_ids;
	Day day;
};

//日ごとの要約の 1 つの投稿
struct DailyPart {
	std::int64_t generation = 0;
	std::int64_t started_at = 0;
	std::optional<std::string> message_id;
};
struct DailyKey : Scope {
	std::string day;
	std::string through;
	int part = 0;
	std::string notice_id;
};

//返事の台帳に書く投稿
struct QuestionPost {
	std::string id;
	std::string channel_id;
	std::string team_id;
	std::string text;
	bool mentions_bot = false;
};
//委託した返事のうち、終わっていない物。管制を上げ直した後に、頼んだ仕事の続きから始めるために残す
struct WaitingAnswer {
	std::int64_t received_at = 0;	//初めに受け付けた時刻
	std::optional<std::string> audience;	//問いだと分かった後は、向けた相手
};

class DiscussionStore {
public:
	//db は ensure_discussion_schema 済み。guild_id は本社のサーバー
	DiscussionStore(lapilli::sqlite::Database db, std::string guild_id) : store_(std::move(db), integer_columns()), guild_id_(std::move(guild_id)) {}

	[[nodiscard]] const std::string& guild_id() const { return guild_id_; }

	//議論の面の持ち主。カテゴリも登録と同じときだけ (カテゴリの中にあるだけでは集めない)
	std::optional<std::string> owner_of(const std::string& surface_id, const std::optional<std::string>& category_id);
	std::optional<std::string> notice_owner_of(const std::string& channel_id, const std::optional<std::string>& category_id);
	std::optional<std::string> notice_channel(const std::string& team_id);
	bool owns_team(const std::string& team_id);	//本社のチームか
	std::vector<std::string> teams();
	std::vector<std::string> discussion_channels(const std::string& team_id);
	//個人相談の部屋か、ナレッジフローが見ているチャンネル (そちらが受け持つ)
	bool is_claimed_elsewhere(const std::string& channel_id);

	void save_post(const std::string& team_id, const std::string& surface_id, const Post& post);

	std::vector<Candidate> candidates();
	bool claim(const Candidate& job);
	std::vector<StoredPost> posts(const Candidate& job);
	void save_decision(const Candidate& job, const std::optional<Decision>& decision);
	bool claim_delivery(const Candidate& job);
	void save_delivery(const Candidate& job, const std::optional<Receipt>& receipt, bool checkpoint, const char* state);
	//前の起動で止まった行を戻す。keep_running なら、判定を待っている行はそのまま残す (running で読む)
	void recover(bool keep_running = false);
	std::vector<Candidate> running();	//判定を待っている範囲
	bool has_daily_range(const Candidate& job);

	std::string accumulate(const DailyKey& range, const std::string& delta);
	void discard(const DailyKey& range);
	std::optional<DailyPart> part(const DailyKey& key);
	DailyPart begin_part(const DailyKey& key, const std::optional<DailyPart>& previous, std::int64_t started_at);
	void receive_part(const DailyKey& key, std::int64_t generation, const std::string& message_id);

	//同じ投稿を 2 度は受け付けない。waiting_since があれば、終わるまで WaitingAnswer も残す
	bool reserve_answer(const QuestionPost& post, std::optional<std::int64_t> waiting_since = std::nullopt);
	std::optional<WaitingAnswer> waiting_answer(const QuestionPost& post);	//受け付けた後に投稿の文が変わっていれば nullopt
	void save_audience(const std::string& message_id, const std::string& audience);
	void forget_waiting(const std::string& message_id);
	//since より後に受け付けて、まだ送っていない返事を、もう一度受け付けられるようにする。それより前の物は忘れる
	void resume_answers(std::int64_t since);
	std::int64_t send_delay(const std::string& channel_id, std::int64_t now);
	bool begin_send(const QuestionPost& post, std::int64_t now);
	void confirm_answer(const std::string& message_id, const std::string& reply_id);

	std::optional<LinkRead> cached_link(const std::string& team_id, const std::string& post_id, const std::string& target);
	LinkRead save_link(const std::string& team_id, const std::string& post_id, const std::string& target, const LinkRead& value);

	//記録した投稿 (channel_id・attachments_json)
	std::optional<Json> recorded_post(const std::string& team_id, const std::string& message_id);
	org::Store& raw() { return store_; }

private:
	org::Store store_;
	std::string guild_id_;
};

} // namespace concordia::discussion
