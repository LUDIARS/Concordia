// Domain: chat-platforms
// C++ 版で残す Discord の slash コマンド (計画の決定 28・30)。
//   - /budget: TS 版と同じ案内の文 (数値は出さない、依頼者の ID は読まない)
//   - /stat: TS 版はセッションの集計 (/v1/stat) を出したが、C++ 版の Cc はセッションを持たないので、
//     Cc 自身の状態 (Hub のサービスの表示・共有の開いた管制カードの数) を出す。持ち主の付いたものは出さない
//   - /projects・/project-code list: project code の登録簿 (計画の決定 37、P7a)。TS 版と同じ文と埋め込み。
//     TS 版は自分の /v1/project-codes を HTTP で読んだが、C++ 版は同じ登録簿を直に読む。
//     /project-code add (登録) は書く旗 (CONCORDIA_PROJECT_CODES_WRITE) があるときだけ登録し、持ち主だけが使える (計画の決定 54。TS 版はギルドの
//     誰でも使えた)。旗が無ければ、届いても「このコマンドは今の Concordia にはありません。」と答える
//   - /prs・/rv-prs: GitHub PR のキューと Revisor local PR の一覧 (計画の決定 40、P7d)。TS 版と同じ文。
//     TS 版は自分の /v1/prs/digest・/v1/prs/revisor/digest を HTTP で読んだが、C++ 版は同じ口を手元で呼ぶ。
//     どちらも TS 版と同じく先に「考え中」を返してから答える (defer)
// 他の残すコマンド (/bug・/confirm・/team-goal・/team-role) は、読む口を P7 で移すときに足す。
#pragma once
#include "notify/discord_interactions.hpp"
#include "notify/release_commands.hpp"
#include "pr/commands.hpp"
#include "projects/registry.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::notify {

inline constexpr std::string_view kSelfBudgetGuidance =
	"AI の相談の上限と、いまどれだけ使っているかは、管理者が管理の画面で確かめて伝えます。知りたいときは管理者に問い合わせてください。"
	"(この Bot では数値を出しません)";

SlashCommand budget_command();

struct StatInputs {
	std::string mode;	//"solo" / "org"
	lapilli::Json hub = lapilli::Json::object();	//HubBoard::snapshot (誰でもない人として)
	std::optional<std::size_t> open_cards;	//共有の開いた管制カード (DB が無ければ nullopt)
};

std::string render_stat(const StatInputs& inputs);
SlashCommand stat_command(std::function<StatInputs()> read);

//登録簿の読み取り。repo が無ければ (DB なし) 失敗として答える
using ProjectRowsReader = std::function<std::vector<projects::ProjectCodeRow>()>;
ProjectRowsReader project_rows_reader(const projects::ProjectCodesRepository* repo);

//TS 版 /projects の答え (登録が無ければ文、あれば埋め込み)。読めなければ「project codes unavailable: <理由>」
InteractionReply render_projects(const ProjectRowsReader& read);
//TS 版 /project-code list の答え (1,900 文字まで)
InteractionReply render_project_code_list(const ProjectRowsReader& read);

SlashCommand projects_command(ProjectRowsReader read);

struct ProjectCodeAddPorts {
	//POST /v1/project-codes と同じ中身 (HTTP の status と本文)
	std::function<LocalCall(const lapilli::Json& body)> add;
	std::function<bool(const std::string& user_id)> allowed;	//持ち主か
};
//add の答え (TS 版 discord/commands/project-code.ts)
InteractionReply project_code_add_reply(const ProjectCodeAddPorts& ports, const std::string& user_id, const lapilli::Json& sub_options);
//add を渡さなければ list だけ
SlashCommand project_code_command(ProjectRowsReader read, std::optional<ProjectCodeAddPorts> add = std::nullopt);

//TS 版 discord/commands/prs.ts・rv-prs.ts
SlashCommand prs_command(pr::LocalGet get);
SlashCommand rv_prs_command(pr::LocalGet get);

} // namespace concordia::notify
