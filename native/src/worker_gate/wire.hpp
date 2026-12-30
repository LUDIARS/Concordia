// Domain: worker-gate
// 公開の 443 でつなぐ道の、共通の形 (契約 cc-worker-gate/2、spec/feature/worker-gate.md)。管制と子の両方が使う。
//   相手の確かめ   authorization: Bearer <管制が出したトークン>。どの要求にも付ける。WSS では開く要求だけ
//   要求           {"v":2,"id","call","params","known"?}
//   答え           {"v":2,"id","worker","status","body"}、断りは {"v":2,"id","worker","refused","retryAfterMs"?}
#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::worker_gate {

inline std::string worker_path(const std::string& worker, bool socket) {
	return "/worker/" + worker + (socket ? "/ws" : "/call");
}

inline constexpr int kGateVersion = 2;
inline constexpr const char* kCallPath = "/worker/call";
inline constexpr const char* kSocketPath = "/worker/ws";
//子が自分だと思っている名前。トークンの持ち主と違えば断る (別の機械のトークンを置いた取り違えに気付くため)
inline constexpr const char* kWorkerHeader = "x-concordia-worker";
inline constexpr std::size_t kMaxFrame = std::size_t{1024} * 1024;

//トークンの頭。記録や画面に混ざった時に、鍵だと分かるようにする
inline constexpr std::string_view kTokenPrefix = "ccw_";
bool is_token(std::string_view text);
std::string bearer(std::string_view token);
//見出しの値からトークンを取り出す。形が違えば nullopt
std::optional<std::string> read_bearer(const std::optional<std::string>& header);

//https の origin (道も問い合わせも無い)。同じ機械の中 (loopback の番地) だけは http でもよい。使えなければ nullopt
struct GateUrl {
	std::string base;	//末尾の / なし
	std::string host;	//Host の値 (既定の port は付かない)
};
std::optional<GateUrl> parse_gate_url(const std::string& text);

} // namespace concordia::worker_gate
