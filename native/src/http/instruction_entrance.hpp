// Domain: http-interface
// 公開の入り口を通って、外のエージェントが指令を取りに来る専用の口 (spec/feature/agent-instructions-bridge.md「C++ 版の専用の口」)。
// 本体とは別の port を 127.0.0.1 だけで開く。入り口 (CloudFront と nginx など) はここへだけ渡すので、画面・管理・台帳の口は、外からは初めから届かない。
//   GET  /v1/instructions?agent=…            受け取り待ちの一覧
//   POST /v1/instructions/:id/{ack|result}   受領・結果
// ほかの道は全部 404。登録・一覧・状態・起動の提案もここには無い。
// 確かめる順: Host と Origin → 道 → 鍵 (同じ機械から来ても要る) → 相手の名前 → 中身。鍵の違いと未設定は分けない (401)。
// Thread-safety: thread-safe。渡した物は stop まで生かす
#pragma once
#include "config/env.hpp"
#include "http/instruction_routes.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <set>
#include <string>

namespace concordia::http {

struct EntranceConfig {
	std::string host;	//この Host の要求だけを受ける (小文字)
	std::uint16_t port = 0;
	std::set<std::string> agents;	//取りに来てよい相手
};
//CONCORDIA_AGENT_ENTRANCE_URL (https://名前) と CONCORDIA_AGENT_ENTRANCE_PORT。CONCORDIA_AGENT_ENTRANCE_AGENTS (カンマ区切り、既定は dots)
//どちらも無ければ nullopt。片方だけ・形が違うなら理由
std::expected<std::optional<EntranceConfig>, std::string> read_entrance_config(const config::Env& env);

class InstructionEntrance {
public:
	InstructionEntrance(EntranceConfig config, InstructionRouteDeps deps);
	~InstructionEntrance() { stop(); }
	InstructionEntrance(const InstructionEntrance&) = delete;
	InstructionEntrance& operator=(const InstructionEntrance&) = delete;

	//開いた port。開けなければ throw する
	std::uint16_t start();
	void stop();
	lapilli::http::ServerResponse handle(const lapilli::http::ServerRequest& request) const;

private:
	EntranceConfig config_;
	InstructionRouteDeps deps_;
	std::unique_ptr<lapilli::http::Server> server_;	//最後に作り、最初に止める
};

} // namespace concordia::http
