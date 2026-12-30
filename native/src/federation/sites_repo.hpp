// Domain: federation
// 連合の拠点の登録簿 (federation_sites) のうち、管制の口が使う分 (TS 版 src/db/federation-sites-repo.ts の写し)。
// 表は TS 版と同じ形。無ければ同じ形で作り、あれば要る列を確かめる (計画の決定 10 と同じ)。
// 拠点の登録・トークンの発行・失効は /v1/federation (http/federation_routes) から使う (計画の決定 25)。
// 担当 guild (departments)・Villa PC との対応は Nexus 側の役割なので書かない (読めれば一覧に出す)。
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
#include <vector>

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

//一覧の 1 行 (TS 版 FederationSiteRow から token_enc を除いたもの)。時刻は秒
struct SiteRow {
	std::string site_id;
	std::optional<std::string> name;
	std::string status;
	std::int64_t created_at = 0;
	std::optional<std::int64_t> revoked_at;
	std::optional<std::int64_t> last_connected_at;
	std::optional<std::int64_t> last_seen_at;
	std::optional<std::string> site_version;
	std::optional<std::string> platform;
	std::optional<std::string> villa_pc_id;	//列が無ければ nullopt
	std::vector<std::string> departments;	//列が無い・読めなければ空
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: now_sec は鍵の中で呼ぶので、そこから呼び返さない
class SitesRepo {
public:
	SitesRepo(lapilli::sqlite::Database db, shared::SecretBox box, std::function<std::int64_t()> now_sec);

	std::optional<SiteRecord> find(const std::string& site_id) const;
	bool is_active(const std::string& site_id) const;
	//revoked・未登録・復号できない・空のトークンは false
	bool verify_token(const std::string& site_id, std::string_view supplied) const;
	void touch_connected(const std::string& site_id, const std::optional<std::string>& site_version, const std::optional<std::string>& platform);
	void touch_seen(const std::string& site_id);

	//created_at, site_id の順 (TS 版 listCurrent と同じ)
	std::vector<SiteRow> list() const;
	//登録してトークンを発行する (TS 版 create と同じ行)。平文のトークンはこの戻り値だけ。同じ ID があれば nullopt
	std::optional<std::string> create(const std::string& site_id, const std::optional<std::string>& name);
	//active の拠点を失効させる。無い・既に失効なら false
	bool revoke(const std::string& site_id);

private:
	mutable std::mutex mutex_;
	mutable lapilli::sqlite::Database db_;
	shared::SecretBox box_;
	std::function<std::int64_t()> now_sec_;
	bool has_departments_ = false;
	bool has_villa_pc_id_ = false;
};

} // namespace concordia::federation
