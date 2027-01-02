// Domain: http-interface
// 外部エージェント (dots・duet・muse・grok・gemini) が定時ジョブの指令を取りに来る口 (TS 版 src/api/agent-instructions.ts のうち、
// 定時ジョブに要る分の写し。計画の決定 71)。
//   GET  /v1/instructions?agent=…[&status&limit]・POST /v1/instructions/:id/{ack|result}  公開側からは専用の鍵が要る
//   GET  /v1/instructions/{history|:id}  同じ機械からだけ
// 指令を登録する口 (POST /v1/instructions) は写さない。登録するのは定時ジョブだけ。/v1/instructions/desk-requests は http/proposal_routes が持つ。
// 公開側の人の確認 (SSO) より前に答えるので、鍵は本文を読む前に確かめる。鍵は値も断った訳も応答に出さない。
#pragma once
#include "cron/instructions.hpp"

#include <lapilli/http/server.hpp>

namespace concordia::http {

struct InstructionRouteDeps {
	cron::Instructions* instructions = nullptr;
	std::string public_host;	//CONCORDIA_INSTRUCTIONS_PUBLIC_HOST。空ならトンネル由来のヘッダーだけで見分ける
	std::function<std::optional<std::string>()> token;	//設定 agent_instructions.intake_token (共用鍵、移行期)。要求のたびに読む
	std::function<std::optional<std::string>(const std::string& agent)> token_for_agent;	//宛先別鍵 agent_instructions.intake_token.<agent> (CC-INST-INV-13)
	std::function<bool()> require_bound;	//true なら共用鍵を拒否し宛先別鍵だけ受ける
	std::function<void(const std::string&)> log;
};

//この口の道でなければ nullopt
std::optional<lapilli::http::ServerResponse> handle_instructions(const InstructionRouteDeps& deps, const lapilli::http::ServerRequest& request);

} // namespace concordia::http
