// Domain: governance
// Discord の /prs・/rv-prs と Slack の /concordia prs の答えの文
// (TS 版 discord/commands/prs.ts・discord/commands/rv-prs.ts・slack/slash.ts の prs の写し)。
// TS 版は自分の口 (/v1/prs/digest・/v1/prs/revisor/digest) を HTTP で読んで (callConcordia)、その答えから文を作った。
// C++ 版は同じ口を手元で呼ぶ (LocalGet)。状態の番号と本文の読み方は callConcordia・fetch と同じ。
#pragma once
#include <functional>
#include <string>
#include <string_view>

namespace concordia::pr {

struct LocalResponse {
	int status = 200;
	std::string body;
};
//path と query (先頭の ? なし) で自分の GET の口を呼ぶ
using LocalGet = std::function<LocalResponse(const std::string& path, const std::string& query)>;

inline constexpr std::string_view kRvPrsFailed = "Revisor local PR 一覧の取得に失敗しました。Concordia の状態を確認してください。";
inline constexpr std::size_t kCommandReplyLimit = 1900;	//UTF-16 の単位

//Discord /prs の答え。失敗は「pr queue failed: <理由>」
std::string prs_command_reply(const LocalGet& get);
//Discord /rv-prs の答え。repository は前後の空白を落として owner/repo で絞る
std::string rv_prs_command_reply(const LocalGet& get, const std::string& repository);
//Slack /concordia prs (と pr) の答え
std::string slack_prs_reply(const LocalGet& get);

} // namespace concordia::pr
