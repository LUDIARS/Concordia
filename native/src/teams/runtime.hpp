// Domain: chat-platforms
// チームの Discord の機能をまとめて動かす (計画の決定 61、P9)。
//   - チームの作成・変更・一時停止、名簿の変更、起動のときに、置き場を登録に合わせ、監査カードと管理の操作面を出す
//   - 1 本の列で順に行い、1 つのチームの失敗で残りを止めない。溢れた分は記録して捨てる (次の知らせか起動で合わせ直す)
// Thread-safety: thread-safe (どの糸から呼んでもよい。Discord へ書くのは列の糸だけ。役職の付け外しは呼んだ糸で行う)
#pragma once
#include "http/slow_lane.hpp"
#include "notify/discord_config.hpp"
#include "teams/cards.hpp"
#include "teams/layout.hpp"
#include "teams/roles.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::teams {

struct RuntimeDeps {
	org::Store* store = nullptr;
	org::Clock clock;
	//会社の Discord のサーバー。使えなければ nullopt
	std::function<std::optional<Guild>(const std::optional<std::string>& subsidiary_id)> guild_for;
	std::function<ManagementViewers()> viewers;	//名簿の管理職以上の Discord の利用者
	notify::DiscordConfigRepository* config = nullptr;	//管理の操作面の投稿と、チャンネル (team_admin_channel_id)
	Log log;
};

class TeamDiscord {
public:
	explicit TeamDiscord(RuntimeDeps deps);

	void start();	//起動のときの合わせ直し
	void stop();	//待っている仕事を終えて止める

	void team_created(const Json& team);
	void team_changed(const std::string& team_id, const std::vector<std::string>& fields);
	void staff_changed();
	void post_report(ReportCard card);

	RoleAssigner& roles() { return assigner_; }
	[[nodiscard]] std::optional<Guild> guild(const std::optional<std::string>& subsidiary_id) const { return deps_.guild_for(subsidiary_id); }
	[[nodiscard]] org::Store& store() { return *deps_.store; }
	[[nodiscard]] const org::Clock& clock() const { return deps_.clock; }
	void log(const std::string& message) const { deps_.log(message); }

private:
	void queue(const std::string& what, std::function<void()> work);
	//team の会社のサーバーで行う。チームが消えた・サーバーが無いときは何もしない
	void with_team(const std::string& team_id, const std::function<void(const Json& team, const Guild& guild)>& work);
	void ensure_layout(const std::string& team_id);
	void ensure_all();
	void refresh_panel();

	RuntimeDeps deps_;
	RoleAssigner assigner_;
	http::SlowLane lane_;
};

} // namespace concordia::teams
