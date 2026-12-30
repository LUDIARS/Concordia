// Domain: session-message-webui
// Web Push の購読と VAPID の鍵の保存 (TS 版 src/db/web-push-repo.ts の写し)。
// 表は TS 版の移行 58 と同じ web_push_config (key/value) と web_push_subscriptions。同じ DB のファイルを別の接続で使う。
// 表が無ければ TS 版と同じ形で作り、あれば列を確かめる (足りなければ起動しない。計画の決定 10 と同じ)。
// VAPID の鍵は TS 版と同じく web_push_config の vapid_public_key / vapid_private_key に base64url の平文で置く
// (TS 版は暗号化していない。暗号化すると TS 版が読めなくなる)。
// 購読した人 (Cernere の利用者) は C++ 版だけの表 web_push_subscription_users に置く (計画の決定 55)。TS 版の表の形は変えない。
// 結び付きは同じ endpoint・client_id の購読があるときだけ効き、人の分からない購読し直しで外れる。
// 購読値 (endpoint・p256dh・auth) と秘密鍵は資格情報なので、例外の文言・ログには出さない。
#pragma once
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace concordia::web_push {

class WebPushSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

inline constexpr std::string_view kVapidPublicKeyKey = "vapid_public_key";
inline constexpr std::string_view kVapidPrivateKeyKey = "vapid_private_key";
//連続でこの回数失敗した購読は止める (TS 版と同じ)
inline constexpr std::int64_t kDisableAfterFailures = 5;

void ensure_web_push_schema(lapilli::sqlite::Database& db);

struct Subscription {
	std::string endpoint;
	std::string client_id;
	std::string p256dh;
	std::string auth;
	std::int64_t fail_count = 0;
};

struct SubscriptionInput {
	std::string client_id;
	std::string endpoint;
	std::string p256dh;
	std::string auth;
	std::optional<std::string> user_id = std::nullopt;	//購読した Cernere の利用者。分からなければ持ち主のカードは届かない
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 鍵を作る関数は鍵の中で呼ぶので、そこから呼び返さない
class WebPushRepository {
public:
	//ensure_web_push_schema を済ませた接続を渡す
	explicit WebPushRepository(lapilli::sqlite::Database db);

	std::optional<std::string> get_config(const std::string& key);
	void set_config(const std::string& key, const std::string& value);
	//VAPID の鍵の組を 1 つのトランザクションで読み、どちらかが無ければ make() の組を両方に書く (TS 版 WebPushService.create と同じ)。
	//返すのは (公開鍵, 秘密鍵) の base64url と、新しく書いたか
	struct StoredKeys {
		std::string public_key;
		std::string private_key;
		bool created = false;
	};
	template <class Make>
	StoredKeys load_or_create_keys(Make make);

	//now は秒 (TS 版と同じ)。同じ endpoint は持ち主の client_id・鍵を差し替え、失敗の数と停止を戻す
	void upsert(const SubscriptionInput& input, std::int64_t now_seconds);
	//user_id を渡せば、その人が購読したものだけ
	std::vector<Subscription> list_active(const std::optional<std::string>& user_id = std::nullopt);
	//client_id を渡せば、その client の購読だけを消す
	void remove(const std::string& endpoint, const std::optional<std::string>& client_id = std::nullopt);
	void record_success(const std::string& endpoint);
	void record_failure(const std::string& endpoint, std::int64_t now_seconds);
	std::size_t count_all();

private:
	void unbind_locked(const std::string& endpoint);
	StoredKeys load_or_create_keys_impl(const std::function<std::pair<std::string, std::string>()>& make);

	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

template <class Make>
WebPushRepository::StoredKeys WebPushRepository::load_or_create_keys(Make make) {
	return load_or_create_keys_impl(std::function<std::pair<std::string, std::string>()>(std::move(make)));
}

} // namespace concordia::web_push
