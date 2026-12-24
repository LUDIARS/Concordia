// Domain: chat-platforms
// チームの Discord の面 (TS 版 src/discord/team-surface-names.ts・src/shared/team-card*.ts・teams-repo.ts の面の部分。計画の決定 61、P9)
// Thread-safety: 関数だけ (状態は org::Store が守る)
#pragma once
#include "org/store.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::teams {

using lapilli::json::Json;

//C++ 版が作る面。TS 版の「AI依頼」「AI作業」はセッションを起こす口なので作らない (決定 1)
inline constexpr std::array<std::string_view, 10> kSurfaces = {"目標", "タスクボード", "チーム相談", "企画相談", "プログラマー", "デザイナー", "サウンド", "プランナー",
	"AI通知", "management"};
inline constexpr std::string_view kGoalSurface = "目標";
inline constexpr std::string_view kNoticeSurface = "AI通知";
inline constexpr std::string_view kForumSurface = "チーム相談";
inline constexpr std::string_view kManagementSurface = "management";	//権限者だけが見る面

std::string surface_channel_name(std::string_view surface);
//Discord がテキストチャンネルの名前を直した後の形 (小文字、空白はハイフン)。作った名前との突き合わせに使う
std::string channel_name_key(std::string_view name);

//POST /v1/teams/:id/cards が受ける種別と、出す面
struct CardKind {
	std::string_view kind;
	std::string_view surface;
	int color;
	std::string_view author;	//空なら付けない
	bool surface_required;	//面が無ければ断る (権限者だけの面には代わりが無い)
};
const std::vector<CardKind>& card_kinds();
const CardKind* find_card_kind(std::string_view kind);

std::optional<std::string> surface_channel(org::Store& store, const std::string& team_id, std::string_view surface);
void save_surface(org::Store& store, const std::string& team_id, std::string_view surface, const std::string& channel_id);
//そのチャンネルがほかのチーム・ほかの面に登録されていないか
bool is_exclusive_surface(org::Store& store, const std::string& team_id, std::string_view surface, const std::string& channel_id);

} // namespace concordia::teams
