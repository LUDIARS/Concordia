// Domain: http-interface
// 答えるまでに 1 秒を大きく超えることのある HTTP の口。本文に ctx を付けるとチェーンとして始められ、続きを後から受けられる
// (受ける側は chain/screen_chains、頼む側は interfaces/remote)。ctx が無ければ、どの口も今までどおり終わるまで待たせる。
// Thread-safety: 変えない表と純関数だけ。
#pragma once
#include <cstdint>
#include <span>
#include <string_view>

namespace concordia::interfaces {

struct SlowOperation {
	std::uint16_t number;	//本体の中だけの番号 (控えに残るので、使った番号は変えず、使い回さない)。サービス間の番号とは別
	const char* name;	//チェーンの根の名前
	const char* method;
	const char* path;	//"/v1/prs/local/:id/merge"
	std::int64_t timeout_ms;
	bool needs_admin = true;	//管理トークンの要る口。鍵で来る道具は、口の側の一覧で決まる
};
std::span<const SlowOperation> slow_operations();
//path は問い合わせを含まない
const SlowOperation* find_slow_operation(std::string_view method, std::string_view path);

} // namespace concordia::interfaces
