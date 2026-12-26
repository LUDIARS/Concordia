// Domain: service-chain
// サービス間の通信の入口 (Celeritas の Node) の置き場。鍵と相手の表を渡して始める。
// 今は Excubitor を呼ぶだけで、待ち受けない。ほかのサービスから受ける操作ができたら、ここで載せる。
#pragma once
#include "chain/link_config.hpp"

#include <celeritas/node.hpp>

#include <expected>
#include <functional>
#include <memory>
#include <string>

namespace concordia::chain {

inline constexpr const char* kSelfService = "concordia";
inline constexpr const char* kExcubitorService = "excubitor";

//Thread-safety: thread-safe。stop は重ねて呼んでよい
class ServiceLink {
public:
	//始められなければ理由 (鍵の値は載せない)。log には資格も中身も渡さない
	static std::expected<std::unique_ptr<ServiceLink>, std::string> start(const LinkConfig& config, std::function<void(const std::string&)> log);
	explicit ServiceLink(std::unique_ptr<celeritas::Node> node, celeritas::PeerAddress excubitor);
	~ServiceLink();
	ServiceLink(const ServiceLink&) = delete;
	ServiceLink& operator=(const ServiceLink&) = delete;

	//Excubitor への口。最初の要求でつなぎ、切れたら次の要求でつなぎ直す
	[[nodiscard]] celeritas::Peer excubitor() const;
	void stop();

private:
	std::unique_ptr<celeritas::Node> node_;
	const celeritas::PeerAddress excubitor_;
};

} // namespace concordia::chain
