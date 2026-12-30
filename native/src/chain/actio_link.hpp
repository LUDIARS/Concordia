// Domain: service-chain
// Actio の一度だけ答える操作 (契約の番号 0x0b)。Actio の spec/interface/service-link.md が正。
// 今の HTTP の口と同じ method と path で頼まれ、対になる操作に読み替える。中身と答えの形は HTTP の口と同じ。
#pragma once
#include "actio/link.hpp"
#include "chain/single_call.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace concordia::chain {

inline constexpr const char* kActioService = "actio";
inline constexpr SinglePeer kActioPeer{.service = kActioService, .contract_version = 1, .unauthenticated = 0x0b02};

struct ActioCall {
	std::uint16_t operation = 0;
	lapilli::Json params;
	int page = 0;	//一覧の 1 ページの件数。一覧でなければ 0
};
//対になる操作が無ければ nullopt
std::optional<ActioCall> actio_call(const std::string& method, const std::string& path, const std::optional<lapilli::Json>& body);

//Thread-safety: thread-safe
class ActioLink final : public actio::Link {
public:
	explicit ActioLink(SingleCaller caller) : caller_(std::move(caller)) {}
	std::optional<actio::LinkReply> call(const std::string& method, const std::string& path, const std::optional<lapilli::Json>& body,
		std::chrono::milliseconds timeout) override;

private:
	SingleCaller caller_;
};

} // namespace concordia::chain
