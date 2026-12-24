// Domain: session-message-webui
// Web Push の送り手 (TS 版 src/push/service.ts の sendNotification と後始末の写し)。
//   - 本文は RFC 8291 (aes128gcm) で暗号化し、RFC 8292 (VAPID) で名乗る。ヘッダーは web-push の既定と同じ
//     (TTL 4 週間、Content-Encoding: aes128gcm、Content-Type: application/octet-stream、Authorization: vapid t=…, k=…)
//   - 2xx は届いた (失敗の数を 0 に戻す)、404 / 410 は購読が無くなったので消す、それ以外は失敗の数を足す (5 回で止まる)
//   - 押し出し先は購読の口と同じ判定 (https の公開の名前) をもう一度通し、接続先も公開のアドレスだけにする
//     (TS 版が書いた行も同じ判定を通す)。試験の口 (http://127.0.0.1:<port>) だけは loopback へつなぐ
// ログ・例外の文言には endpoint・p256dh・auth・秘密鍵・本文を出さない (status と件数だけ)。
#pragma once
#include "web_push/notification.hpp"
#include "web_push/repository.hpp"
#include "web_push/subscription_check.hpp"
#include "web_push/vapid.hpp"

#include <lapilli/http/client.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace concordia::web_push {

//web-push の既定と同じ 4 週間
inline constexpr std::int64_t kDefaultTtlSeconds = 2419200;

using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

enum class SendKind { delivered, gone, failed };

struct SendOutcome {
	SendKind kind = SendKind::failed;
	int status = 0;
	//失敗の種類 (英語の短い語。資格情報は含めない)
	std::string error;
};

struct SenderOptions {
	VapidKeys keys;
	std::string subject = std::string(kDefaultVapidSubject);
	EndpointPolicy policy;
	Fetch fetch;
	//秒 (UNIX 時刻)
	std::function<std::int64_t()> now_seconds;
};

class PushSender {
public:
	explicit PushSender(SenderOptions options);
	SendOutcome send(const Subscription& subscription, std::string_view payload) const;
	//要求を組み立てるところまで (試験で中身を確かめる)
	lapilli::http::ClientRequest build_request(const Subscription& subscription, std::string_view payload) const;

private:
	SenderOptions options_;
};

struct DeliveryReport {
	std::size_t attempted = 0;
	std::size_t delivered = 0;
	std::size_t removed = 0;
	std::size_t failed = 0;
};

//購読の全部 (持ち主のある知らせは、その人の購読) へ 1 つの知らせを送り、結果を台帳に残す
class WebPushService {
public:
	WebPushService(WebPushRepository& repo, PushSender sender, std::function<std::int64_t()> now_seconds,
		std::function<void(const std::string&)> warn);
	DeliveryReport notify(const Notification& notification);

private:
	WebPushRepository& repo_;
	PushSender sender_;
	std::function<std::int64_t()> now_seconds_;
	std::function<void(const std::string&)> warn_;
};

} // namespace concordia::web_push
