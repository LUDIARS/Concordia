// Domain: chat-platforms
// Slack の slash コマンド (`/concordia <sub>` と `/co-<sub>`) に答える (TS 版 src/slack/slash.ts の runSlackSlash・formatHelp と
// bot.ts の slash_commands の受け口の写し。計画の決定 28・35、P6e)。
//   - 残すのは stat / prs / help だけ。spawn・end・rename・/co-spawn はセッションのためのもの (決定 28 の B) で、C++ 版の Cc には無い
//   - stat: TS 版はセッションの集計 (/v1/stat) だったが、C++ 版の Cc はセッションを持たないので、Discord の /stat (決定 30) と同じく
//     Hub のサービスの数え上げと共有の開いた管制カードの数を出す。持ち主の付いたものは出さない
//   - prs (と pr): TS 版と同じく /v1/prs/digest の Markdown を返す (計画の決定 40、P7d)。C++ 版は同じ口を手元で呼ぶ (read_prs)。
//     read_prs が無い構成 (試験) では、まだ使えないと答える
//   - 答えは TS 版と同じく ack の payload で、本人にだけ見せる (response_type: ephemeral)。response_url は使わない
//   - C++ 版の追加: Bot のワークスペース (auth.test の team_id) の外と、Hub のチャンネルの外からは断る (Discord のギルドの外と同じ考え)
// 本文 (利用者の打った文) はログに出さない。返す文は text::neutralize を通し、誰も呼ばない。
#pragma once
#include "notify/discord_commands.hpp"
#include "slack/socket_mode_session.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::slack {

inline constexpr std::string_view kSlashOutsideTeam = "このワークスペースではこの操作は利用できません。";
inline constexpr std::string_view kSlashOutsideChannel = "このチャンネルではこの操作は利用できません。Hub のチャンネルで使ってください。";
//Discord の kInteractionUnknownCommand と同じ文
inline constexpr std::string_view kSlashUnknownCommand = "このコマンドは今の Concordia にはありません。";
inline constexpr std::string_view kSlashPrsUnavailable = "PR キューは今の Concordia ではまだ使えません。";
inline constexpr std::string_view kSlashFailed = "コマンドを処理できませんでした。少し待ってからもう一度試してください。";
inline constexpr std::string_view kSlashBusy = "混み合っています。少し待ってからもう一度試してください。";

std::string format_help();
//Slack の mrkdwn で Concordia の状態を書く (Discord の render_stat と同じ中身)
std::string render_stat(const notify::StatInputs& inputs);

struct SlashDeps {
	std::string channel_id;	//Hub のチャンネル
	//Bot のワークスペース (分からなければ nullopt。そのときは断る)
	std::function<std::optional<std::string>()> team_id;
	std::function<notify::StatInputs()> read_stat;
	std::function<std::string()> read_prs;	//`/concordia prs` の答え (pr::slack_prs_reply)
	std::function<void(const std::string&)> warn;
};

//答える文 (neutralize 済み)
std::string decide_slash(const SlashDeps& deps, const SlashEnvelope& envelope);
//ack の payload ({response_type: ephemeral, text})
lapilli::Json slash_payload(const std::string& text);

} // namespace concordia::slack
