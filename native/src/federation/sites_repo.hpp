// Domain: federation
// 連合の拠点の登録簿 (federation_sites) のうち、管制の口が使う分 (TS 版 src/db/federation-sites-repo.ts の写し)。
// 表は TS 版と同じ形。無ければ同じ形で作り、あれば要る列を確かめる (計画の決定 10 と同じ)。
// 拠点の登録・トークンの発行・失効は /v1/federation (http/federation_routes) から使う (計画の決定 25)。
// 担当 guild (departments)・Villa PC との対応は Nexus 側の役割なので書かない (読めれば一覧に出す)。
// トークンは secret-box で暗号化して保存されている。照合は復号した値と定数時間で比べる。
// 接続の申請 (spec/feature/federation-join.md) から入った拠点には、列 scope に任せた範囲が入る。ほかの方法で登録した拠点は NULL で、今までどおり。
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
	std::optional<std::string> scope;	//申請から入った拠点だけ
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

	//接続の申請を受ける時だけ呼ぶ。列 scope が無ければ足す
	void open_scopes();
	//申請から入った拠点なら任せた範囲 (語をカンマで並べた物)。ほかの拠点と、無い拠点は nullopt
	std::optional<std::string> scope(const std::string& site_id) const;
	//申請から入った拠点に、その範囲が任せてあるか。ほかの方法で登録した拠点は、全部任せてある
	bool allows(const std::string& site_id, std::string_view part) const;
	//申請から入った拠点の資格を出す。無ければ登録し、前に申請から入った拠点なら資格を入れ替える (前の物は、その場で使えない)。
	//ほかの方法で登録した拠点には出さない。also は同じ transaction の最後に呼び、false なら全部戻す
	std::optional<std::string> issue_joined(const std::string& site_id, const std::string& name, const std::string& scope, const std::function<bool(lapilli::sqlite::Database&)>& also);
	//受け取りの答えが届かなかった時に、同じ物をもう 1 度返すためだけに使う。申請から入った、使える拠点の物だけ
	std::optional<std::string> joined_token(const std::string& site_id) const;

private:
	mutable std::mutex mutex_;
	mutable lapilli::sqlite::Database db_;
	shared::SecretBox box_;
	std::function<std::int64_t()> now_sec_;
	bool has_departments_ = false;
	bool has_villa_pc_id_ = false;
	bool has_scope_ = false;
};

} // namespace concordia::federation
