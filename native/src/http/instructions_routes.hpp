// 外部エージェント宛て指令の口 (spec/feature/agent-instructions-bridge.md、TS 版 src/api/agent-instructions.ts の写し)。
//   POST /v1/instructions            登録 (loopback のみ。公開側は 403)
//   GET  /v1/instructions            ポーリング (?agent=muse&status=pending&limit=10、古い順)
//   POST /v1/instructions/:id/ack    受領確認 (202 新規 / 200 duplicate / 409 終了済み / 404)
//   POST /v1/instructions/:id/result 結果報告 (202 / 200 duplicate / 409 異なる結果、delivered / failed 付き)
//   GET  /v1/instructions/:id        状態確認 (loopback のみ、TS 版と同じ)
// CONCORDIA_INSTRUCTIONS=1 のときだけ生やす (repo が無ければ 404)。公開経由の鍵 (x-excubitor-token) は
// ローカル起動 (Muse の VM 内) では使わないので写していない。公開側の判定は接続元と RequestContext で行う。
// 本文は固定スキーマ (未知の項目・型違い・文字数 / バイト数超過は 400、エラーは {error:{code,message}})。
#pragma once
#include "agent_instructions/repository.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct InstructionRouteDeps {
	//無ければ /v1/instructions は生やさない (404)
	agent_instructions::InstructionRepository* repo = nullptr;
	std::function<void(const std::string&)> log;
};

std::optional<lapilli::http::ServerResponse> handle_instructions(const InstructionRouteDeps& deps,
	const lapilli::http::ServerRequest& request, const RequestContext& context);

//DB を読む口 (作業の列で答える)
bool instructions_routes_need_lane(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
