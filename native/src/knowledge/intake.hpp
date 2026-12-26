// Domain: knowledge-flow
// Discord と Slack の投稿・編集・📚 を記事の受付へ渡す (TS 版 src/knowledge-flow/article-triggers.ts・src/discord/{knowledge-flow,knowledge-reaction}.ts・
// src/slack/knowledge-reaction.ts。計画の決定 71、P9-13)
//   - 📚 はどのチャンネルでも効く。押せるのは knowledge_intake の権限を持つ人だけ。非公開スレッドは個別に登録した物だけ
//   - 監視チャンネルの投稿を自動で受けるのは、設定が入のときだけ。設定に関わらず、監視チャンネルの投稿はほかの受付へ回さない
// Thread-safety: thread-safe。REST を読むので作業の列で呼ぶ (handles だけは Gateway の糸から呼べる)
#pragma once
#include "discussion/posts.hpp"
#include "knowledge/store.hpp"
#include "slack/web_api.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>

namespace concordia::knowledge {

struct DiscordIntakeDeps {
	std::shared_ptr<const teams::Guild> guild;
	std::function<bool(const std::string& user_id)> intake_allowed;
	std::function<void(const std::string&)> log;
};

class DiscordIntake {
public:
	DiscordIntake(org::Store& store, DiscordIntakeDeps deps) : store_(store), deps_(std::move(deps)), places_(deps_.guild) {}

	//チャンネルの知らせを覚える
	void observe(const std::string& event, const Json& data) { places_.observe(event, data); }
	//この投稿・リアクションはナレッジフローが受け持つか。Discord は読みに行かない (場所を知らないチャンネルは、登録した物だけを受け持つ)
	[[nodiscard]] bool handles(const std::string& event, const Json& data);
	//handles が true の物を処理する
	void handle(const std::string& event, const Json& data);

private:
	//監視している相手のチャンネル (公開スレッドなら親)。監視していなければ nullopt
	[[nodiscard]] std::optional<std::string> watched(const std::string& channel_id, const std::optional<discussion::ChannelPlace>& place) const;
	[[nodiscard]] bool registered(const std::string& channel_id) const;
	void receive(const discussion::Post& post, const std::string& watch, const std::string& event_id, bool once);
	void react(const Json& data);
	void command(const Json& data);

	org::Store& store_;
	DiscordIntakeDeps deps_;
	discussion::ChannelPlaces places_;
};

struct SlackIntakeDeps {
	std::set<std::string> scopes;	//CC_KNOWLEDGE_SLACK_SCOPES の <チーム>/<チャンネル>
	std::function<std::optional<std::string>()> bot_user_id;
	std::function<bool(const std::string& user_id)> intake_allowed;
	const slack::SlackWebApi* api = nullptr;
	std::function<void(const std::string&)> log;
};
//監視チャンネルの投稿と編集。記録できなければ投げる (呼ぶ側は ack しない)
void receive_slack_message(org::Store& store, const SlackIntakeDeps& deps, const std::string& team, const std::string& event_id, const Json& event);
bool is_slack_books(const Json& event);
//📚。記録できなければ投げる
void receive_slack_books(org::Store& store, const SlackIntakeDeps& deps, const std::string& team, const Json& event);

} // namespace concordia::knowledge
