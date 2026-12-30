// Domain: service-chain
// サービス間の通信の入口 (Celeritas の Node) と、相手の確かめ方の置き場。
// 相手はだれか、呼んでよいか、要求に付ける資格は、Cernere から受け取る一覧で決まる (Cernere spec/interface/service-link.md)。
// 確かめる処理と Cernere とのセッションは Portus の ServiceTrust・ServiceSession が持つ。
// 待ち受けるのは、受ける操作を渡されたときだけ。委託 (delegation_service.hpp) は同じ PC から、ワーカーの取り次ぎ (run_relay_service.hpp) は config.remote の番地で受ける。
#pragma once
#include "chain/link_config.hpp"

#include <celeritas/node.hpp>
#include <portus/service_session.hpp>
#include <portus/service_trust.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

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
	//operations は、受ける操作を作る。空なら待ち受けない。渡す trust は ServiceLink と同じだけ生きる
	using MakeOperations = std::function<std::vector<celeritas::Operation>(const portus::ServiceTrust& trust)>;
	static std::expected<std::unique_ptr<ServiceLink>, std::string> start(const LinkConfig& config, const Log& log, const MakeOperations& operations = {});
	~ServiceLink();
	ServiceLink(const ServiceLink&) = delete;
	ServiceLink& operator=(const ServiceLink&) = delete;

	//その相手への口。最初の要求でつなぎ、切れたら次の要求でつなぎ直す
	[[nodiscard]] celeritas::Peer peer(const char* service, const PeerPlace& place) const;
	//別の PC からの待ち受けの、実際の port。待ち受けていなければ 0
	[[nodiscard]] std::uint16_t remote_port() const;
	//いま Cernere とのセッションが開いているか
	[[nodiscard]] bool authority_open() const { return session_ && session_->open(); }
	//Cernere から、相手の一覧を一度でも受け取ったか
	[[nodiscard]] bool authority_listed() const { return !trust_.revision().empty(); }
	//最後に受け取った一覧で、その鍵 (指紋) がそのサービスの物か
	[[nodiscard]] bool registered(const std::string& service, const std::string& key_sha256) const { return trust_.service_for_key(key_sha256) == service; }
	//そのサービスに、その権限が登録されているか
	[[nodiscard]] bool has_scope(std::string_view service, std::string_view scope) const { return trust_.has_scope(service, scope); }
	//一覧が変わるたびに、セッションの糸から呼ぶ。始めた後にも入れられる
	void on_authority_change(std::function<void()> changed);
	//そのサービスを呼ぶときの serviceAuth。取りに行く間は待つ。呼んでよい相手でない・取れないなら空
	std::string service_auth(std::string_view service);
	//相手に断られた資格を捨てる。次の service_auth が取り直す
	void forget_auth(std::string_view service);
	void stop();

private:
	portus::ServiceTrust trust_;	//node_ より長く生かす
	std::unique_ptr<celeritas::Node> node_;
	std::unique_ptr<portus::ServiceSession> session_;	//最初に止める
	std::mutex changed_mutex_;
	std::function<void()> changed_;
};

} // namespace concordia::chain
