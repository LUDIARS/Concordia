// Domain: team-discussion-conversation
// 議論の面の投稿を読み、記録する (TS 版 src/discord/{team-discussion,team-discussion-history,message-attachments}.ts。計画の決定 71、P9-11)。
//   - 集めるのは、登録した相談面とその公開スレッドの、人の投稿だけ。Bot・webhook・システム・非公開スレッドは除く
//   - 添付は情報 (id・名前・種類・大きさ) だけを持つ。URL は期限付きなので、要るときに投稿を読み直す
// Thread-safety: ChannelPlaces・PostCollector は thread-safe
#pragma once
#include "discussion/answerer.hpp"
#include "discussion/store.hpp"
#include "teams/guild.hpp"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::discussion {

//Discord の message (Gateway・REST)。id・channel_id・author が無ければ nullopt
std::optional<Post> parse_post(const Json& message);
//画像として扱う添付か (種類か名前の拡張子)
bool is_image_attachment(const std::optional<std::string>& content_type, const std::string& name);
Json describe_attachments(const Json* attachments);

struct ChannelPlace {
	int type = 0;
	std::optional<std::string> parent_id;
};

//チャンネルの種類と親。Gateway の知らせで覚え、知らない物は REST で読む
class ChannelPlaces {
public:
	explicit ChannelPlaces(std::shared_ptr<const teams::Guild> guild) : guild_(std::move(guild)) {}
	void observe(const std::string& event, const Json& data);
	void remember(const teams::Channel& channel);
	//覚えている物だけ。REST は呼ばない
	std::optional<ChannelPlace> known(const std::string& channel_id);
	//無い・別のサーバーなら nullopt。Discord の失敗は投げる
	std::optional<ChannelPlace> find(const std::string& channel_id);

private:
	std::shared_ptr<const teams::Guild> guild_;
	std::mutex mutex_;
	std::map<std::string, ChannelPlace> places_;
};

class PostCollector {
public:
	PostCollector(DiscussionStore& store, std::shared_ptr<const teams::Guild> guild) : store_(store), guild_(std::move(guild)), places_(guild_) {}

	ChannelPlaces& places() { return places_; }
	//人の投稿の面を持つチーム。集めない投稿なら nullopt
	std::optional<std::string> owner(const Post& post);
	//集める投稿なら記録して、チームを返す
	std::optional<std::string> collect(const Post& post);
	//チームの相談面と公開スレッドの過去の投稿を全部集め、直近 24 時間の投稿を返す。読めなければ投げる
	std::vector<Post> read_history(const std::string& team_id, std::int64_t started_at, const std::function<bool()>& stopped);

private:
	struct Surface {
		std::string team_id;
		std::string surface_id;
	};
	std::optional<Surface> surface_of(const Post& post);
	void read_channel(const std::string& channel_id, const std::string& team_id, std::int64_t started_at, const std::function<bool()>& stopped, std::vector<Post>& recent);

	DiscussionStore& store_;
	std::shared_ptr<const teams::Guild> guild_;
	ChannelPlaces places_;
};

//返事の届け方。🤖 を付け、送る前に元の投稿を読み直し、メンションせずに返信する。guild・collector・stopping は長く生きること
AnswerDelivery answer_delivery(const teams::Guild& guild, PostCollector& collector, const Post& post, const std::string& team_id, const std::atomic<bool>& stopping);

} // namespace concordia::discussion
