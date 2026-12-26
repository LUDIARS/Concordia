// Domain: service-chain
// サービス間の通信の入口 (Celeritas の Node) と、相手の確かめ方の置き場。
// 相手はだれか、呼んでよいか、要求に付ける資格は、Cernere から受け取る一覧で決まる (Cernere spec/interface/service-link.md)。
// 確かめる処理と Cernere とのセッションは Portus の ServiceTrust・ServiceSession が持つ。
// 今は Excubitor と Revisor を呼ぶだけで、待ち受けない。ほかのサービスから受ける操作ができたら、ここで載せる。
#pragma once
#include "chain/link_config.hpp"

#include <celeritas/node.hpp>
#include <portus/service_session.hpp>
#include <portus/service_trust.hpp>

#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace concordia::chain {

//Cernere の登録の名前 (storage_slug) と同じ
inline constexpr const char* kSelfService = "concordia";
inline constexpr const char* kExcubitorService = "excubitor";
inline constexpr const char* kRevisorService = "revisor";
inline constexpr const char* kCernereService = "cernere";

//Thread-safety: thread-safe。stop は重ねて呼んでよい
class ServiceLink {
	//start だけが作れる印
	struct Started {
		explicit Started() = default;
	};

public:
	ServiceLink(Started, const LinkConfig& config);
	using Log = std::function<void(const std::string&)>;
	//始められなければ理由 (鍵の値は載せない)。log には資格も中身も渡さない。Cernere には、始めた後に自分の糸からつなぐ
	static std::expected<std::unique_ptr<ServiceLink>, std::string> start(const LinkConfig& config, const Log& log);
	~ServiceLink();
	ServiceLink(const ServiceLink&) = delete;
	ServiceLink& operator=(const ServiceLink&) = delete;

	//その相手への口。最初の要求でつなぎ、切れたら次の要求でつなぎ直す
	[[nodiscard]] celeritas::Peer peer(const char* service, const PeerPlace& place) const;
	//そのサービスを呼ぶときの serviceAuth。取りに行く間は待つ。呼んでよい相手でない・取れないなら空
	std::string service_auth(std::string_view service);
	//相手に断られた資格を捨てる。次の service_auth が取り直す
	void forget_auth(std::string_view service);
	void stop();

private:
	portus::ServiceTrust trust_;	//node_ より長く生かす
	std::unique_ptr<celeritas::Node> node_;
	std::unique_ptr<portus::ServiceSession> session_;
};

} // namespace concordia::chain
