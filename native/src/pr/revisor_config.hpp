// Domain: revisor-credentials
// Revisor の連携の設定 (workflow token) の状態と解決 (TS 版 src/pr/revisor-config.ts の revisorConfigStatus・
// resolveRevisorWorkflowToken と src/pr/revisor-token.ts の写し)。保存 (PUT) は P7e。
//   - 出所は DB の revisor_config の workflow_token_enc だけ (env は読まない。TS 版と同じ)
//   - 暗号化した値は SecretBox で戻す。戻せない (鍵違い・壊れた値) なら無いものとする。平文はそのまま使う (移行のため)
//   - 値は前後の空白を落とし、空なら未設定
//   - C++ 版は鍵を作らないので、暗号化した値があって鍵が無いときは KeyUnavailable (口は 503 で答える)
// token の値はログにも応答にも出さない。
#pragma once
#include "shared/secret_box.hpp"

#include <lapilli/json.hpp>

#include <optional>
#include <string>

namespace concordia::pr {

inline constexpr const char* kRevisorWorkflowTokenKey = "workflow_token_enc";

struct RevisorTokenResolution {
	std::string token;	//空なら未設定
	bool key_unavailable = false;	//暗号化した値があるのに鍵が無い
};

//stored は revisor_config の workflow_token_enc の値。box は鍵が無ければ nullptr
RevisorTokenResolution resolve_revisor_workflow_token(const std::optional<std::string>& stored, const shared::SecretBox* box);
//{ workflow_token_set, source: "db" | "none" }
lapilli::Json revisor_config_status_json(const RevisorTokenResolution& resolution);

} // namespace concordia::pr
