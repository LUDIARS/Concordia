// Domain: consultation
// 個人相談の部屋 (/hideout)。人どうしの相談だけで、AI には何も渡さない
// (TS 版 src/consultation/hideout/・src/db/hideout-repo.ts・src/discord/hideout-*.ts・commands/hideout.ts。計画の決定 65、P9)。
//   - 部屋の ID は依頼 (interaction) の ID。作った結果が分からないときは、同じ名前の部屋を探して続け、作り直さない
//   - 権限の変更は「する」と書いてから行い、途中で止まれば同じ変更をやり直す
// Thread-safety: HideoutService は thread-safe (1 件ずつ順に行う)
#pragma once
#include "notify/discord_interactions.hpp"
#include "org/store.hpp"
#include "private_rooms/channel.hpp"

#include <mutex>

namespace concordia::private_rooms {

struct Viewer {
	std::string id;
	std::string reason;	//requester・approver・invited
};

struct HideoutOperation {
	std::string action;	//invite・remove・close
	std::string user_id{};	//close なら空
	bool operator==(const HideoutOperation&) const = default;
};

struct Hideout {
	std::string id;
	std::string guild_id;
	std::string requester_id;
	std::optional<std::string> channel_id;
	std::string status;	//provisioning・open・closed
	std::vector<Viewer> viewers;
	std::optional<HideoutOperation> pending;
};

//閲覧者になる名簿の人の役職の下限 ("manager"・"executive")。有効な相談の受付部署のうち厳しい方
std::string hideout_approver_role(const std::vector<Json>& departments);
//断る理由。無ければ通す
std::optional<std::string> refuse_operation(const Hideout& room, const std::string& actor_id, const HideoutOperation& operation);

void ensure_hideout_schema(lapilli::sqlite::Database& db);

class HideoutStore {
public:
	explicit HideoutStore(lapilli::sqlite::Database db) : store_(std::move(db)) {}
	bool create(const std::string& id, const std::string& guild_id, const std::string& requester_id, const std::vector<Viewer>& viewers);
	std::optional<Hideout> find(const std::string& id);
	std::optional<Hideout> find_by_channel(const std::string& guild_id, const std::string& channel_id);
	std::vector<Hideout> needs_recovery(const std::string& guild_id);
	void bind_channel(const std::string& id, const std::string& channel_id);
	void open(const std::string& id, const std::string& message_id);
	bool begin(const std::string& id, const HideoutOperation& operation);
	void finish(const std::string& id, const HideoutOperation& operation, const Hideout& next);

private:
	org::Store store_;
};

//部屋の Discord の側。失敗は投げる
struct HideoutPort {
	std::function<std::vector<std::string>()> approvers;	//このサーバーにいる権限者
	//部屋のチャンネル。may_create でなければ探すだけ
	struct Room {
		std::string channel_id;
		std::function<std::string()> send_guidance;	//案内の投稿の ID
	};
	std::function<std::optional<Room>(const Hideout& room, bool may_create)> provision;
	std::function<std::string(const std::string& channel_id, const HideoutOperation& operation)> apply;	//applied・member_missing・channel_missing
};

struct HideoutDiscord {
	std::shared_ptr<const teams::Guild> guild;
	CategoryMemory category;
	std::function<std::vector<std::string>()> roster;	//名簿の権限者 (サーバーにいるかは問わない)
	std::function<void(const std::string&)> log;
};
HideoutPort hideout_port(HideoutDiscord discord);

class HideoutService {
public:
	HideoutService(HideoutStore& store, HideoutPort port, std::string guild_id, std::function<void(const std::string&)> log)
		: store_(store), port_(std::move(port)), guild_id_(std::move(guild_id)), log_(std::move(log)) {}

	//部屋のチャンネルの ID。確かめられなければ nullopt
	std::optional<std::string> start(const std::string& id, const std::string& requester_id);
	//断った・できなかった理由。済めば nullopt
	std::optional<std::string> operate(const std::string& channel_id, const std::string& actor_id, const HideoutOperation& operation);
	//途中で止まった部屋を続ける
	void recover();

private:
	std::optional<std::string> provision(const Hideout& room, bool may_create);
	std::optional<std::string> apply(const Hideout& room, const HideoutOperation& operation);

	std::mutex mutex_;
	HideoutStore& store_;
	HideoutPort port_;
	std::string guild_id_;
	std::function<void(const std::string&)> log_;
};

//post は時間の掛かる仕事を別の列に積む
notify::SlashCommand hideout_command(HideoutService& service, std::function<bool(std::function<void()>)> post, std::function<void(const std::string&)> log);

} // namespace concordia::private_rooms
