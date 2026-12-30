// Domain: nexus-intake
// 拠点ごとに、人が認めた設定の正本 (計画の決定 90)。表 nexus_settings_grants の 1 行が 1 つの拠点。
//   締める変更は届いたその場で効かせ、緩める変更は、その拠点の持ち主が認めるまで待たせる。
//   revision は認めた分が変わるたびに 1 増え、取り消しや登録し直しの後も小さくならない (行は消さない)。
// 表は C++ 版だけの表。時刻は epoch ms。だれが認められるかは呼ぶ側 (settings_approval・http) が確かめる。
// Thread-safety: thread-safe (org::Store が守る)。続けて行う読み書きは 1 つのトランザクションの中。
#pragma once
#include "nexus/settings_grants.hpp"
#include "org/store.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::nexus {

struct SiteSettings {
	std::string site_id;
	std::int64_t revision = 0;
	Grants approved;	//いま認めている分の全部
	std::optional<std::string> approved_by;	//Cernere の利用者 ID
	std::optional<std::int64_t> approved_at;
	Grants received;	//最後に届いた一覧
	std::optional<std::int64_t> received_at;	//無ければ、登録してから (し直してから) まだ届いていない
	bool declined = false;	//届いた一覧を断ったか、認めた分を取り消した
	std::int64_t since = 0;	//認めを待ち始めた・断った時刻

	[[nodiscard]] Grants waiting() const { return loosening(approved, received); }
	//待っている変更の名前。拠点・revision・届いた一覧の全部から作る。無ければ nullopt
	[[nodiscard]] std::optional<std::string> request_id() const;
};

class SettingsStore {
public:
	explicit SettingsStore(lapilli::sqlite::Database db);

	//届いた一覧と突き合わせ、締める分を外した後の姿を返す。同じ一覧なら何度でも同じ答え
	SiteSettings put(const std::string& site_id, const Grants& received, std::int64_t now_ms);

	struct Decided {
		bool done = false;	//false は、見ていた変更がもう無いか、変わっている
		std::optional<SiteSettings> site;
	};
	//届いた一覧の全部を認める。断った後でも、同じ物を認められる
	Decided approve(const std::string& site_id, const std::string& request_id, const std::string& owner, std::int64_t now_ms);
	Decided decline(const std::string& site_id, const std::string& request_id, std::int64_t now_ms);
	//認めた分を全部取り消す。同じ一覧がまた届いても、断ったままにする
	std::optional<SiteSettings> revoke(const std::string& site_id, std::int64_t now_ms);
	//拠点の登録が消えた。認めた分も届いた一覧も捨て、revision だけを残す
	void forget(const std::string& site_id);
	//認めた人が、もうその拠点の持ち主でなければ、認めた分を捨てる。捨てた拠点
	std::vector<std::string> drop_former_owners(const std::map<std::string, std::string>& owners);

	std::optional<SiteSettings> find(const std::string& site_id);
	std::vector<SiteSettings> list();	//拠点 ID の順

private:
	org::Store store_;
};

} // namespace concordia::nexus
