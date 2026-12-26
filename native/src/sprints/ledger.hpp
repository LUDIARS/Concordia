// Domain: sprint-dialogues
// スプリントの人の判断の台帳 (TS 版 src/sprint-dialogues/{domain,repository}.ts。計画の決定 62、P9)。
// 正本は Actio。Actio が今の様子 (投影) を置き、Cc は Discord のスレッドで人の答えを受けて、Actio が取りに来るまで持つ。
//   - 投影は版の番号で前にだけ進む。同じ版で中身が違えば断る
//   - やり直せない外の操作 (作成・投稿) は、先に「する」と書いてから行う。結果が分からなければ自動ではやり直さない
//   - 答えは、押した人・サーバー・スレッド・版に結んだ券で 1 回だけ受ける
// LLM の相談 (sprint_dialogue_conversations) は写さない (決定 1)。表は TS 版と同じ形で、無ければ作る。
// Thread-safety: Ledger は thread-safe (org::Store が守る)
#pragma once
#include "org/store.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::sprints {

using lapilli::json::Json;

//版の食い違い・期限切れなど、利用者にそのまま見せる理由
class DialogueConflict : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct Dialogue {
	std::string id;
	Json projection;	//Actio の投影 (検査を通った形)
	std::string delivery_status;	//pending | delivered | failed | unknown
	std::optional<std::string> last_error;
	std::optional<std::string> thread_id;
	std::optional<std::string> guild_id;
	bool thread_intent = false;
	std::optional<std::string> card_id;
	std::int64_t delivered_revision = 0;

	[[nodiscard]] std::string text(const char* key) const { return projection.at(key).get<std::string>(); }
	[[nodiscard]] bool flag(const char* key) const { return projection.at(key).get<bool>(); }
	[[nodiscard]] std::int64_t revision() const { return projection.at("revision").get<std::int64_t>(); }
};
//Actio への応答の形
Json receipt(const Dialogue& dialogue);
//押されたカードが今の版・そのスレッドの物でなければ DialogueConflict
void assert_human_choice(const Dialogue& dialogue, std::int64_t revision, const std::string& channel_id, const std::string& guild_id);

struct EventRecord {
	Json event;
	std::optional<Json> acknowledgement;	//{outcome, reason}
};
struct PhaseNotice {
	std::string id;
	std::string dialogue_id;
	Json projection;
};
struct Surface {
	std::optional<std::string> forum_id;
	bool intent = false;
};
struct Choice {
	std::string id;
	std::string dialogue_id;
	std::string user_id;
	std::string guild_id;
	std::string thread_id;
	std::int64_t revision = 0;
	std::string action;
	std::int64_t expires_at = 0;
};
struct ChoiceAnswer {
	std::string event_id;
	std::string user_id;
	std::string guild_id;
	std::string thread_id;
	std::string reason;
	std::vector<std::string> task_ids;
};
//1 回だけ送る投稿の置き場 (段階の知らせか、反映の結果)
enum class Outbox { notices, events };

void ensure_schema(lapilli::sqlite::Database& db);

class Ledger {
public:
	Ledger(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms) : store_(std::move(db)), now_ms_(std::move(now_ms)) {}

	std::optional<Dialogue> find(const std::string& key);
	std::optional<Dialogue> by_id(const std::string& id);
	std::vector<Dialogue> list();
	std::vector<Dialogue> pending();	//届ける物 (待ち時間を過ぎた分、50 件まで)
	Dialogue publish(const Json& projection);

	Surface surface(const std::string& guild_id);
	bool claim_forum(const std::string& guild_id);
	void forum_rejected(const std::string& guild_id);
	void save_forum(const std::string& guild_id, const std::string& forum_id);
	bool claim_thread(const std::string& id);
	void thread_rejected(const std::string& id);
	void save_thread(const std::string& id, const std::string& guild_id, const std::string& thread_id);
	void save_card(const std::string& id, std::int64_t revision, const std::string& message_id);
	void delivery_error(const std::string& id, const std::string& status, const std::string& error);	//1 分待たせる
	bool delivery_ready(const std::string& id);

	std::vector<PhaseNotice> notices();
	std::vector<EventRecord> results();	//Actio が答えた、まだ知らせていない物
	bool claim(Outbox box, const std::string& id);
	void delivered(Outbox box, const std::string& id);
	void rejected(Outbox box, const std::string& id);

	void issue_choice(const Choice& choice);
	EventRecord consume_choice(const std::string& choice_id, const ChoiceAnswer& answer);
	std::optional<EventRecord> event(const std::string& id);
	std::vector<Json> pending_events(std::int64_t limit);
	void acknowledge(const std::string& id, const Json& acknowledgement);

private:
	std::int64_t exec(const std::string& sql, const std::vector<Json>& params);
	std::vector<Dialogue> query(const std::string& where, const std::vector<Json>& params);

	org::Store store_;
	std::function<std::int64_t()> now_ms_;
};

} // namespace concordia::sprints
