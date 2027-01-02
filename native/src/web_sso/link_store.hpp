// Domain: web-access
// @spec Cernere への自動接続 / 鍵の置き場所
// Cernere から受け取った、この Concordia の資格情報 (1 行だけ)。秘密は暗号化して置き、鍵は DB の外にある。
// Thread-safety: thread-safe (org::Store の mutex)
#pragma once
#include "org/store.hpp"
#include "shared/secret_box.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace concordia::web_sso {

struct LinkCredentials {
	std::string project_key;
	std::string client_id;
	std::string client_secret;
	std::string linked_by;	//最初につないだ Cernere の利用者。別の管理者がつなぎ直しても変わらない
};

//どの Cernere の、どの名前としてつながったか。違えば、その資格情報は使わない
struct LinkPlace {
	std::string cernere_url;
	std::string public_host;
	std::string owner_id; // 保護された運用設定。空なら既存接続の利用だけ。
};

class LinkStore {
public:
	LinkStore(lapilli::sqlite::Database db, shared::SecretBox box);

	//つながっていない・場所が違う・鍵をなくして開けないなら nullopt
	[[nodiscard]] std::optional<LinkCredentials> load(const LinkPlace& place);
	// 登録・再接続の引き換え前と、書き込みのトランザクション内で確かめる。
	[[nodiscard]] bool may_link(const LinkPlace& place);
	// Persistent single flight. A lost redeem reply must survive a process restart.
	void begin_exchange(const LinkPlace& place);
	void definitely_refused();
	// 登録済みの本人、公開ホスト、Cernere の組は変えられない。
	LinkCredentials save(const LinkPlace& place, LinkCredentials credentials, std::int64_t now_ms);

	[[nodiscard]] const shared::SecretBox& box() const { return box_; }

private:
	org::Store store_;
	shared::SecretBox box_;
};

} // namespace concordia::web_sso
