// Domain: sprint-dialogues
// スプリントの確認カード・段階の知らせ・反映の結果を Discord の「スプリント」フォーラムへ届ける
// (TS 版 src/discord/sprint-dialogues-{delivery,surface}.ts。計画の決定 62、P9)。
//   - 作成と投稿は 1 回だけ。応答を失ったときは、印 (受付 ID) を持つ Bot 自身の投稿やスレッドを探し、無ければ「不明」で止める
//   - Discord がはっきり断った (4xx) ときだけ、1 分後にもう一度試す
// Thread-safety: 1 本の糸からだけ deliver を呼ぶ
#pragma once
#include "sprints/ledger.hpp"
#include "teams/guild.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::sprints {

struct Thread {
	std::string id;
	std::string name;
	bool archived = false;
};

//フォーラムとスレッドの REST。失敗は teams::DiscordError
class ForumRest {
public:
	ForumRest(std::shared_ptr<const notify::DiscordRest> rest, std::string guild_id) : rest_(std::move(rest)), guild_id_(std::move(guild_id)) {}
	[[nodiscard]] const std::string& guild_id() const { return guild_id_; }
	[[nodiscard]] std::string bot_user_id() const;

	[[nodiscard]] std::vector<Json> forums() const;	//サーバーのフォーラム (Discord の channel)
	std::string create_forum(const std::string& name, const std::string& topic, const std::optional<std::string>& parent_id) const;
	[[nodiscard]] std::optional<Thread> thread(const std::string& thread_id, const std::string& forum_id) const;	//そのフォーラムのスレッドでなければ nullopt
	[[nodiscard]] std::vector<Thread> threads_named(const std::string& forum_id, const std::string& suffix) const;	//閉じた物も。読み切れなければ投げる
	std::string create_thread(const std::string& forum_id, const std::string& name, const Json& message) const;	//最初の投稿の ID はスレッドと同じ
	void open(const std::string& thread_id) const;

	[[nodiscard]] Json message(const std::string& thread_id, const std::string& message_id) const;
	//Bot 自身の、本文が suffix で終わる投稿があるか。読み切れなければ投げる
	[[nodiscard]] bool has_post(const std::string& thread_id, const std::string& bot_id, const std::string& suffix) const;
	void edit(const std::string& thread_id, const std::string& message_id, const Json& message) const;
	void send(const std::string& thread_id, const Json& message, const std::optional<std::string>& attachment) const;

private:
	Json request(const std::string& method, const std::string& path, const std::optional<Json>& body = std::nullopt) const;
	std::shared_ptr<const notify::DiscordRest> rest_;
	std::string guild_id_;
};

struct DeliveryDeps {
	Ledger* ledger = nullptr;
	std::optional<ForumRest> forum;
	std::function<std::optional<std::string>()> parent_id;	//フォーラムを置くカテゴリ。無ければカテゴリの外
	std::string origin;	//Actio の画面の origin
	std::function<bool()> stopped;
	std::function<void(const std::string&)> log;
};

class Delivery {
public:
	explicit Delivery(DeliveryDeps deps) : deps_(std::move(deps)) {}
	//溜まっている分を 1 回だけ届ける。失敗は台帳に書き、例外は外へ出さない
	void deliver();

private:
	void run();
	void deliver_card(const Dialogue& dialogue);
	//フォーラムとスレッド。無ければ作る
	std::string ensure_forum();
	Thread ensure_thread(const std::string& forum_id, const Dialogue& dialogue);
	//配達済みのスレッド (閉じていれば開ける)
	std::string known_thread(const Dialogue& dialogue);
	void post_once(const Dialogue& dialogue, Outbox box, const std::string& id, const std::string& marker, const std::function<std::string()>& text);
	void record_failure(const std::string& dialogue_id, const std::exception& error);

	DeliveryDeps deps_;
	std::string bot_id_;
};

} // namespace concordia::sprints
