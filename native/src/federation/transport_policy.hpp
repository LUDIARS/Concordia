// Domain: federation
// 連合の口の接続元の決まり (TS 版 src/federation/transport-policy.ts のうち管制側の分)。
// 拠点との間は tailnet (WireGuard) を正とし、管制の listener は loopback か tailnet の IP からだけ受ける (CC-FED-T2)。
#pragma once
#include <string>
#include <string_view>

namespace concordia::federation {

//角括弧と IPv4 射影の IPv6 ("::ffff:1.2.3.4") を剥がした素のアドレス
std::string normalize_address(std::string_view address);
bool is_loopback_address(std::string_view address);
//Tailscale の 100.64.0.0/10 と fd7a:115c:a1e0::/48。名前 (MagicDNS) は解決先を確かめられないので認めない
bool is_tailnet_address(std::string_view address);
//CC-FED-T2: 連合の口が受ける接続元か (空は受けない)
bool is_allowed_federation_remote(std::string_view remote_address);

} // namespace concordia::federation
