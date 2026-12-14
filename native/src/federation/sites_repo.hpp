// 連合の拠点の登録簿 (federation_sites) のうち、管制の口が使う分 (TS 版 src/db/federation-sites-repo.ts の写し)。
// 表は TS 版と同じ形。無ければ同じ形で作り、あれば要る列を確かめる (計画の決定 10 と同じ)。
// 拠点の登録とトークンの発行・失効は TS 版の管理 API のまま (C++ 版の管理 API は後の段)。
// トークンは secret-box で暗号化して保存されている。照合は復号した値と定数時間で比べる。
#pragma once
#include "shared/secret_box.hpp"

#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

namespace concordia::federation {

class SitesSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct SiteRecord {
	std::string site_id;
	std::optional<std::string> name;
	std::string status;	//active / revoked
};

class SitesRepo {
public:
	SitesRepo(lapilli::sqlite::Database db, shared::SecretBox box, std::function<std::int64_t()> now_sec);

	std::optional<SiteRecord> find(const std::string& site_id) const;
	bool is_active(const std::string& site_id) const;
	//revoked・未登録・復号できない・空のトークンは false
	bool verify_token(const std::string& site_id, std::string_view supplied) const;
	void touch_connected(const std::string& site_id, const std::optional<std::string>& site_version, const std::optional<std::string>& platform);
	void touch_seen(const std::string& site_id);

	//テストと登録の下ごしらえ用 (TS 版 create と同じ行を作る)。平文のトークンを返す
	std::string create_for_test(const std::string& site_id, const std::optional<std::string>& name);

private:
	mutable std::mutex mutex_;
	mutable lapilli::sqlite::Database db_;
	shared::SecretBox box_;
	std::function<std::int64_t()> now_sec_;
};

} // namespace concordia::federation
