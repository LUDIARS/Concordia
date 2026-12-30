// Domain: runtime-orchestration
// リアクション操作 (RWF) の組み立て (TS 版 src/discord/{reactions,rwf-panel}.ts と bootstrap の配線。計画の決定 71)。
//   - Discord のリアクションを受け、依頼窓口のスレッドか、TS 版が作ったセッションのスレッドの中なら操作として扱う。ほかの場所では何も起こさない
//   - Concordia の投稿 (discord_message_map にある物) への反応は chat_message_reactions に残す
// Thread-safety: on_dispatch は Gateway の糸から。仕事は自分の作業の列で順に行う
#pragma once
#include "config/env.hpp"
#include "federation/task_ledger.hpp"
#include "http/reaction_routes.hpp"
#include "http/slow_lane.hpp"
#include "notify/discord_gateway_session.hpp"
#include "org/store.hpp"
#include "pr/revisor.hpp"
#include "projects/registry.hpp"
#include "reactions/runner.hpp"
#include "staff/repository.hpp"
#include "teams/guild.hpp"

namespace concordia::app {

inline constexpr int kReactionIntents = 1 << 10;	//GUILD_MESSAGE_REACTIONS

struct ReactionRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;
	bool enabled = false;
	settings::ConfigTables* config = nullptr;
	const config::Env* env = nullptr;
	std::function<std::string()> workspace_root;
	dictionary::SkillCatalog* catalog = nullptr;
	const projects::ProjectCodesRepository* projects = nullptr;
	federation::TaskLedger* ledger = nullptr;	//無ければ積めない (理由を返す)
	std::function<std::vector<pr::LocalPr>()> local_prs;
	staff::StaffRepository* staff = nullptr;
	std::function<bool(const std::string& user_id, staff::StaffCapability capability)> allowed;
	std::optional<teams::Guild> guild;	//無ければ口だけ
	std::function<void(const std::string&)> log;
};

class ReactionRuntime {
public:
	explicit ReactionRuntime(ReactionRuntimeDeps deps);
	~ReactionRuntime() { stop(); }
	[[nodiscard]] http::ReactionRouteDeps routes();
	[[nodiscard]] bool listening() const { return deps_.enabled && deps_.guild; }
	void on_dispatch(const notify::GatewayDispatch& dispatch);
	//待っている仕事を終えてから止める
	void stop() { lane_.stop(); }
	void process(bool added, const lapilli::json::Json& data);	//1 件の処理 (テストからも呼ぶ)

private:
	struct Place {
		bool thread = false;	//操作を受ける場所か
		bool session = false;
		std::optional<std::string> project;
	};
	Place place_of(const std::string& channel_id);
	void record(bool added, const std::string& message_id, const std::string& user_id, const std::string& emoji);
	reactions::Ports ports();
	void reply(const std::string& channel_id, const std::string& message_id, lapilli::json::Json embed) const;

	ReactionRuntimeDeps deps_;
	org::Store store_;
	reactions::EntryFile entries_;
	reactions::Runner runner_;
	http::SlowLane lane_{1, 32};
};

} // namespace concordia::app
