// Domain: configuration
// Discord と Slack の接続の設定の状態と更新 (TS 版 src/discord/conn-config.ts・src/slack/config.ts・member-map.ts・session-member-invite.ts の写し。
// 計画の決定 53)。値は 1 つずつ DB → env の順で決まる。トークンは「設定済みか」だけを返す。
#pragma once
#include "config/env.hpp"
#include "settings/config_tables.hpp"

#include <lapilli/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace concordia::settings {

//GET の本文 (runtime は口が足す)
lapilli::Json discord_status(const ConfigReader& db, const config::Env& env);
lapilli::Json slack_status(const ConfigReader& db, const config::Env& env);

//更新。body は検査済みの物で、無い鍵は据え置き、null か空文字は消す (env へ戻す)
void apply_discord_patch(const lapilli::Json& body, ConfigOps& ops);
void apply_slack_patch(const lapilli::Json& body, ConfigOps& ops);

//形が違えば投げる (文言は 400 の本文に出す)
class InvalidMember : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//Discord ID → Slack ID の対応表 [{discord_user_id, slack_user_id}]。壊れた保存値は空
lapilli::Json slack_member_map(const ConfigReader& db);
void set_slack_member_map(const lapilli::Json& entries, ConfigOps& ops);
//全てのセッションのチャンネルへ招く Slack の利用者
std::vector<std::string> slack_always_invite(const ConfigReader& db);
void set_slack_always_invite(const std::vector<std::string>& user_ids, ConfigOps& ops);

//起動のときに使う接続の値を DB → env で決めるための env の写し: 名前が下の表にあれば DB の値を先に返す (計画の決定 53)。
//  CONCORDIA_DISCORD_TOKEN・CONCORDIA_DISCORD_GUILD_ID。DB で無効 (conn_enabled=0) なら CONCORDIA_DISCORD_ENABLED は無いものとして返す
//  (DB で有効でも env の旗が無ければ点けない)
std::optional<std::string> discord_env_with_db(const ConfigReader& db, const config::Env& env, std::string_view name);

} // namespace concordia::settings
