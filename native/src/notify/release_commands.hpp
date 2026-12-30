// Domain: chat-platforms
// 確認と Excubitor の起動の slash コマンド (P7f)。TS 版の次の写し:
//   - src/discord/commands/confirm.ts (/confirm list|start|ok|ng)。TS 版は自分の /v1/confirm を HTTP で叩いたが、C++ 版は同じ口を
//     手元で呼び、同じ status と本文から同じ文を作る。考え中と答えはチャンネルの皆に見せる (deferReply())。
//     TestWorkflow の旗が無ければ登録しない (TS 版の COMMAND_WORKFLOWS と同じ)
//   - src/discord/commands/excubitor.ts (/ex-run は start、/ex-reboot は restart)。持ち主だけ (TS 版の kill_switch の門)。
//     Excubitor のプロジェクトの一覧を読み、止まっている (restart は全部の) 動かせる部品を Excubitor に順に頼む (concordia は最後)。
//     TS 版との違い: プロジェクトの候補の補完 (autocomplete) と 5 分の写しは写していない (毎回一覧を読む。名前は手で打つ)
// どちらも起動・ビルドを待つので、考え中を返した後の仕事は専用の列に積む (SlashCommand::post)。
#pragma once
#include "excubitor/client.hpp"
#include "excubitor/service_work.hpp"
#include "notify/discord_interactions.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace concordia::notify {

//手元の口の答え (HTTP の status と本文)
using LocalCall = std::pair<int, lapilli::Json>;

struct ConfirmCommandPorts {
	std::function<LocalCall()> list;
	std::function<LocalCall(const std::string& action, const lapilli::Json& body)> action;
	//start / ok / ng を使ってよい人か。無ければ誰も使えない (一覧は誰でも読める)
	std::function<bool(const std::string& user_id)> allowed;
	//start / ok / ng の仕事を積む (積めなければ false)
	std::function<bool(std::function<void()>)> post;
};

//TS 版 renderList
std::string render_confirm_list(const lapilli::Json& confirms);
//TS 版 callConcordia の失敗の文 (body.error か body.message の文字列、無ければ HTTP <status>)
std::string local_call_error(const LocalCall& call);
//1 回分の答え (sub は list / start / ok / ng)
std::string confirm_reply(const ConfirmCommandPorts& ports, const std::string& sub, const std::string& user_id, const lapilli::Json& sub_options);

SlashCommand confirm_command(ConfirmCommandPorts ports);

// ---- /ex-run・/ex-reboot ----

//TS 版 controlTargets (無効・監視だけ・動かせない runtime を除き、start は動いているものも除く。concordia は最後)
std::vector<excubitor::ProjectComponent> control_targets(const excubitor::Project& project, excubitor::ServiceAction action);
//TS 版 findProject (code か name の大小を無視した一致。大小は ASCII だけ)
std::optional<excubitor::Project> find_project(const std::vector<excubitor::Project>& projects, const std::string& value);

//TS 版 ExcubitorControlResult のうち使う分
struct ExControlResult {
	bool ok = false;
	std::optional<std::string> stdout_text;
	std::optional<std::string> stderr_text;
	std::optional<std::string> command;
	std::optional<std::string> error;
	bool stopped = false;	//Concordia が止まるので途中で抜けた
};
//POST /api/v1/services/:code/control の答え → 結果 (TS 版 controlExcubitorService。届かなければ error に理由)
ExControlResult parse_ex_control(int status, const std::string& body);
//TS 版 formatControlSummary
std::string format_control_summary(const std::string& title, const std::vector<std::pair<std::string, ExControlResult>>& results);

struct ExCommandPorts {
	//GET /api/v1/projects (actor discord-command)。読めなければ throw
	std::function<std::vector<excubitor::Project>()> projects;
	//POST /api/v1/services/:code/control (actor discord-command)
	std::function<ExControlResult(const std::string& code, excubitor::ServiceAction action)> control;
	//途中で Concordia が再起動しても続けられる仕事の口。あれば、起動と再起動はこれで頼み、control は使わない
	excubitor::ServiceWork* work = nullptr;
	//持ち主か (kill_switch)
	std::function<bool(const std::string& user_id)> allowed;
	std::function<bool(std::function<void()>)> post;
	std::function<void(const std::string&)> log;
};

//考え中の後の仕事 (edit は途中の「積んだ」の知らせ)
//channel_id は、再起動の後に結果を出す所
std::string ex_reply(const ExCommandPorts& ports, excubitor::ServiceAction action, const std::string& project_code,
	const std::function<void(const std::string&)>& edit, const std::string& channel_id = {});

//前の回が残した仕事の続き。/ex-run・/ex-reboot の仕事でなければ nullopt
struct ResumedEx {
	std::string channel_id;
	std::string text;	//空なら、また途中で抜けた (次の起動で続ける)
};
std::optional<ResumedEx> resume_ex(const ExCommandPorts& ports, const excubitor::Work& work);

SlashCommand ex_run_command(ExCommandPorts ports);
SlashCommand ex_reboot_command(ExCommandPorts ports);

inline constexpr std::string_view kOwnerOnlyReply = "この操作はこの Cc の持ち主だけが行えます。";

} // namespace concordia::notify
