// Domain: worker-gate
// ワーカーに渡すトークンの登録簿 (spec/feature/worker-gate.md 第 3 章)。正本は管制。
//  - 平文は出す時に 1 度だけ返し、残すのはハッシュだけ
//  - 1 台に 1 つ。入れ替えの間だけ、前の物が短く残る
//  - 任せる拠点もここで決まる。1 つの拠点を 2 台に任せない
// Thread-safety: thread-safe。DB を使えなければ throw する
#pragma once
#include "org/store.hpp"
#include "worker_gate/trust.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::worker_gate {

inline constexpr int kDefaultTokenDays = 90;
inline constexpr int kMostTokenDays = 365;
inline constexpr std::int64_t kTokenOverlapMs = 60LL * 60 * 1000;	//入れ替えた後、前の物が使える間。止めたい時は revoke

class Tokens {
public:
	struct Options {
		std::function<std::int64_t()> now_ms;
		std::function<bool(const std::string& site)> site_exists;	//拠点の登録簿にあり、失効していないか
		std::set<std::string> taken_names;	//ほかの道 (CONCORDIA_WORKERS) のワーカーと、その拠点
		std::set<std::string> taken_sites;
	};
	Tokens(lapilli::sqlite::Database db, Options options);

	struct Issued {
		std::string token;	//秘匿値。返すのはこの 1 度だけ
		std::int64_t expires_at = 0;
	};
	//by は、Cernere でログインした人の利用者の番号。できなければ理由の語
	std::expected<Issued, std::string> issue(const std::string& worker, const std::set<std::string>& sites, int days, const std::string& by, const Trust& trust = {});
	//新しい物を出し、前の物は短い間だけ残す。拠点と、ほかに任せた物 (Trust) は変えない
	std::expected<Issued, std::string> rotate(const std::string& worker, int days, const std::string& by);
	//全部をその場で終わらせる。使える物が無ければ false
	bool revoke(const std::string& worker, const std::string& by);
	//その人が出した、まだ使える物を全部終わらせる (辞めた人の分など)。終わらせたワーカーの名前
	std::vector<std::string> revoke_issued_by(const std::string& issuer, const std::string& by);

	struct Holder {
		std::string worker;
		std::string id;	//トークンの番号。秘密ではない
	};
	//使えるトークンなら持ち主。使った時刻も残す (細かくは書かない)
	std::optional<Holder> open(std::string_view token);
	//その番号が、まだ使えるか
	bool live(const std::string& id);
	bool serves(const std::string& worker, const std::string& site);
	//チームの投稿や記事が入る「考える仕事」を渡してよいか。拠点の仕事とは別に、出す時に選ぶ
	bool thinks(const std::string& worker);
	//審査の頼みを渡してよいか。これも、出す時に選ぶ
	bool reviews(const std::string& worker);
	//オートループを任せたワーカーなら、その拠点
	std::optional<std::string> loop_site(const std::string& worker);
	//ワーカーごとの一覧。平文もハッシュも出さない
	lapilli::Json view();

private:
	struct Row {
		std::string id;
		std::string worker;
		std::set<std::string> sites;
		std::string issued_by;
		std::int64_t issued_at = 0;
		std::int64_t expires_at = 0;
		std::int64_t last_used_at = 0;
		Trust trust;
	};
	void reload();
	std::expected<Issued, std::string> add(org::Tx& tx, const std::string& worker, const lapilli::Json& sites, int days, const std::string& by, const Trust& trust) const;

	org::Store store_;
	Options options_;
	std::mutex mutex_;
	std::map<std::string, Row, std::less<>> rows_;	//ハッシュ → 使える行。表の写しで、書いた後に読み直す
};

} // namespace concordia::worker_gate
