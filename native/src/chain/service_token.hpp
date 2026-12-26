// Domain: service-chain
// 要求に付けるサービスの資格 (serviceAuth)。Cernere の service token (宛先つき、15 分) を取り、切れる 60 秒前まで使い回す。
#pragma once
#include <lapilli/http/client.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace concordia::chain {

struct ServiceTokenConfig {
	std::string cernere_url;	//末尾の / は無し
	std::string client_id;
	std::string client_secret;	//秘匿値
	std::string audience;	//宛先のサービスの project key
};

//Thread-safety: thread-safe。取り直しは 1 本ずつ (待たせる)。再入: fetch と now_ms は鍵の中で呼ぶので、そこから呼び返さない
class ServiceToken {
public:
	using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
	ServiceToken(ServiceTokenConfig config, Fetch fetch, std::function<std::int64_t()> now_ms);

	//今使える資格。取れなければ空 (理由は値を入れずに reason() へ)
	std::string get();
	//相手に断られた。次の get で取り直す
	void drop();
	std::string reason() const;

private:
	bool renew(std::int64_t now);

	const ServiceTokenConfig config_;
	const Fetch fetch_;
	const std::function<std::int64_t()> now_ms_;
	mutable std::mutex mutex_;
	std::string token_;
	std::int64_t usable_until_ = 0;
	std::string reason_;
};

} // namespace concordia::chain
