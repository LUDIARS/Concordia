// Domain: session-message-webui
// 購読の口の入力の検査 (TS 版 src/api/push.ts の zod の検査の写し)。
// 断るときの文言は TS 版と同じく ZodError の message (issues を JSON.stringify(…, null, 2) したもの) にする。
//   購読:   { client_id: 1〜128 字, subscription: { endpoint, keys: { p256dh, auth } } }
//   解除:   { client_id: 1〜128 字, endpoint }
//   endpoint: 2048 字まで、URL として読め、https・既定のポート・資格情報なし・# なし・ドットを含む名前 (IP でない)・
//             localhost / .localhost / .local / .internal / .home.arpa でない
//   鍵:      8〜512 字の base64url (末尾の = は 2 つまで)
// 試験用に、http://127.0.0.1:<port> の下だけを押し出し先として許す口 (EndpointPolicy::test_base) を持つ。
// 本番では設定しない (起動のときに目立つ警告を出す)。
#pragma once
#include "web_push/repository.hpp"

#include <lapilli/json.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace concordia::web_push {

struct EndpointPolicy {
	//"http://127.0.0.1:<port>" (試験だけ)。この後ろに "/" が続く endpoint を許す
	std::optional<std::string> test_base;
};

//TS 版の HttpsEndpointSchema の refine と同じ判定 (試験の口を足したもの)
bool is_allowed_endpoint(std::string_view endpoint, const EndpointPolicy& policy);
//試験の口の値の形か ("http://127.0.0.1:<1〜65535>")
bool is_valid_test_base(std::string_view base);

struct SubscribeParse {
	std::optional<SubscriptionInput> input;
	//断るときの本文の error (ZodError の message)
	std::string error;
};

struct UnsubscribeInput {
	std::string client_id;
	std::string endpoint;
};

struct UnsubscribeParse {
	std::optional<UnsubscribeInput> input;
	std::string error;
};

//body は c.req.json().catch(() => null) と同じく、読めなければ null
SubscribeParse parse_subscribe(const lapilli::Json& body, const EndpointPolicy& policy);
UnsubscribeParse parse_unsubscribe(const lapilli::Json& body, const EndpointPolicy& policy);

} // namespace concordia::web_push
