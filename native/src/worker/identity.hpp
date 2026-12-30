// Domain: execution-worker
// 公開の道で名乗るための、この機械の身元 (spec/feature/worker-gate.md 第 3 章)。`concordia-worker setup` が作る。
// 秘密鍵はこの機械で作り、外へ出さない。ファイルは、この利用者だけが読める。公開鍵は、管理者が Cernere に登録する。
#pragma once
#include "worker_gate/wire.hpp"

#include <expected>
#include <string>

namespace concordia::worker {

struct Identity {
	worker_gate::GateUrl control;
	std::string node;	//concordia_worker_…
	worker_gate::PrivateKey key;
	std::string control_key;	//管制の公開鍵 32 バイト
};

//path を読む。無い・壊れているなら理由 (値は載せない)
std::expected<Identity, std::string> read_identity_file(const std::string& path);
void write_identity_file(const std::string& path, const Identity& identity);

//つなぎ先の案内から、path に身元を作る。もうあれば鍵はそのままで、管制の場所と鍵だけを直す (復旧)。
//new_key なら鍵を作り直す。別の名前の案内は、new_key のときだけ受ける。できなければ理由
std::expected<Identity, std::string> set_up(const std::string& path, const std::string& invitation, bool new_key);

} // namespace concordia::worker
