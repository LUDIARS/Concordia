// Domain: chat-platforms
// Cc の AI との会話の表 (計画の決定 83、spec/feature/cc-assistant-chat.md)。C++ 版だけの表。
//   assistant_chat_threads: 会話 1 つ。running_* は AI が答えている途中の発言
//   assistant_chat_messages: 発言と答えと知らせの文。道具の結果は残さず、使った操作の名前と成否だけを残す
// 会話は持ち主だけの物なので、読み書きの口は必ず owner を取る。最後の発言から 30 日で消す。
// Thread-safety: thread-safe (org::Store が守る)。
#pragma once
#include "ai/messages.hpp"
#include "org/store.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::chat {

using lapilli::json::Json;

struct UsedOperation {
	std::string name;	//操作の一覧の名前
	bool ok = false;
};

enum class Role { User, Assistant, Notice };

class AssistantStore {
public:
	AssistantStore(lapilli::sqlite::Database db, org::Clock clock);

	//{id, title, created_at, updated_at, busy}。時刻は epoch ms
	Json create(const std::string& owner);
	std::vector<Json> threads(const std::string& owner);	//新しい順
	std::optional<Json> thread(const std::string& owner, const std::string& id);
	std::vector<Json> messages(const std::string& id);	//{id, role, text, operations, created_at}
	bool remove(const std::string& owner, const std::string& id);

	enum class Begin { Started, Duplicate, Busy, NotFound };
	//発言を書いて、答えている途中にする。has_room が false なら始めずに Busy
	Begin begin(const std::string& owner, const std::string& id, const std::string& request_id, const std::string& text, bool has_room);
	//この発言にまだ答えている途中か (会話が消されたら false)
	bool running(const std::string& id, const std::string& request_id);
	//この発言より前の、AI に渡す発言。知らせと、AI が断った発言は入れない
	std::vector<ai::Turn> history(const std::string& id, const std::string& request_id);
	//答え (Assistant) か知らせ (Notice) を書いて、途中の印を外す。forget なら、この発言を後の会話に渡さない
	void finish(const std::string& id, const std::string& request_id, Role role, const std::string& text, const std::vector<UsedOperation>& used, bool forget);
	//started_before より前に始まって終わっていない発言を「途中で止まりました」にする。起動のときは全部
	std::size_t interrupt(std::optional<std::int64_t> started_before = std::nullopt);
	//30 日を過ぎた会話を消す
	std::size_t sweep();

private:
	org::Store store_;
	org::Clock clock_;
};

inline constexpr const char* kInterrupted = "途中で止まりました。続けるときは、もう一度送ってください。";

} // namespace concordia::chat
