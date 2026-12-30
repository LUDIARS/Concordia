// Domain: service-chain
// 一度だけ答える操作で、ほかのサービスを呼ぶ共通の部分。資格を付け、断られたら一度だけ取り直す。
// ほかの送り直しはしない (読み取りをやり直すかは、呼ぶ側が決める)。
#pragma once
#include "chain/service_link.hpp"

#include <celeritas/outgoing.hpp>
#include <lapilli/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace concordia::chain {

//呼ぶ相手。番号の正本は、相手のリポの spec/interface/service-link.md
struct SinglePeer {
	const char* service;
	std::uint16_t contract_version;
	std::uint16_t unauthenticated;	//資格を断る error の番号
};

//Thread-safety: thread-safe。通信を止めた後に呼んでもよい (届かなかったと答える)
class SingleCaller {
public:
	SingleCaller(std::shared_ptr<ServiceLink> link, SinglePeer peer, const PeerPlace& place);

	//params を CBOR で運べるか (整数でない数と、大きすぎる物は運べない)
	[[nodiscard]] static bool carries(const lapilli::Json& params);
	//答え、断り、届かなかった理由のどれか。wait は、資格を取った後の一回分の上限
	[[nodiscard]] celeritas::Answer call(std::uint16_t operation, const lapilli::Json& params, std::chrono::milliseconds wait) const;

private:
	std::shared_ptr<ServiceLink> link_;
	SinglePeer service_;
	celeritas::Peer peer_;
};

} // namespace concordia::chain
