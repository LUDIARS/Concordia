// Domain: federation-join
// 接続の申請を受ける設定 (spec/feature/federation-join.md 第 7 章)。3 つとも書いた時だけ開く。
//   CONCORDIA_FEDERATION_ENTRANCE_URL       拠点がつなぐ公開の URL (https://名前)。この名前の要求だけを受ける
//   CONCORDIA_FEDERATION_ENTRANCE_PORT      申請の HTTPS を受ける port。127.0.0.1 だけで待つ。Cc の画面や管理の口とは別の番号
//   CONCORDIA_FEDERATION_ENTRANCE_WS_PORT   つないだ後の WSS を受ける port。同上
//   CONCORDIA_FEDERATION_ENTRANCE_ORG       (省ける) 認めてよい人の組織。Cernere の組織の ID。書けば、ほかの組織の owner・admin は認められない
//   ほかに CONCORDIA_FEDERATION_LISTEN=1 (拠点の登録) と、画面の Cernere のログイン (web_sso/config.hpp) が要る
#pragma once
#include "config/env.hpp"
#include "worker_gate/wire.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>

namespace concordia::federation_join {

struct JoinConfig {
	worker_gate::GateUrl url;
	std::uint16_t port = 0;
	std::uint16_t ws_port = 0;
	std::string organization;	//空なら、Cc の画面に入れる owner・admin ならだれでも
};
//どれも無ければ nullopt。欠けている・形が違う・2 つの port が同じなら理由
std::expected<std::optional<JoinConfig>, std::string> read_join_config(const config::Env& env);

} // namespace concordia::federation_join
