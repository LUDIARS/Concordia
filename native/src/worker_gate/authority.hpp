// Domain: worker-gate
// 機械の身元の正本への窓 (spec/feature/worker-gate.md 第 3 章)。本番は Cernere の一覧 (chain::Runtime)。管制は、鍵を登録も発行も失効もしない。
// 正本を替えるときは、この 5 つを渡し替える。
// Thread-safety: 渡す関数は、どの糸から呼んでもよく、待たない物にする
#pragma once
#include <functional>
#include <string>

namespace concordia::worker_gate {

struct Authority {
	//一覧を一度でも受け取ったか。まだなら、だれも認めず「資格待ち」と答える
	std::function<bool()> listed;
	//その名前・公開鍵 (指紋) が登録されていて、管制につないでよいか。要求ごとに聞く
	std::function<bool(const std::string& worker, const std::string& key_sha256)> admits;
	//その名前に、その権限 (資源:動作) があるか。呼ぶ操作ごとに聞く
	std::function<bool(const std::string& worker, const std::string& scope)> allows;
	//正本と今つながっているか。切れている間は、新しい起動を許さない
	std::function<bool()> open;
	//一覧が変わるたびに呼ぶ関数を 1 つ預ける。空を渡すと外す (戻った後は、もう呼ばれない)
	std::function<void(std::function<void()> changed)> on_change;
};

} // namespace concordia::worker_gate
