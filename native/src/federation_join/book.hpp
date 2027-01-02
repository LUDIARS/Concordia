// Domain: federation-join
// @spec 拠点からの接続の申請 / 3. 状態・4. 資格と、渡す相手の確かめ
// まだ登録の無い拠点 (クラウドの Nexus など) が出した、接続の申請の控え。正本は管制の DB の federation_joins。
//   申請 → 人が認める → 申請した相手が 1 度だけ受け取る → その資格でつながる
//  - 申請しただけでは、拠点の登録簿 (federation_sites) に何も書かない。資格は、受け取る時に登録簿と同じ transaction で出す
//  - 申請した相手は、自分で作った 2 つの値で確かめる。問い合わせの鍵 (poll) と、受け取りの鍵 (claim)。ここに残すのは、どちらも SHA-256 だけ
//  - 資格の値は、この表にも記録にも書かない
// Thread-safety: thread-safe。DB を使えなければ throw する
#pragma once
#include "federation/sites_repo.hpp"
#include "org/store.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::federation_join {

inline constexpr const char* kScopeConnect = "connect";	//つないで、空きを申告するだけ
inline constexpr std::int64_t kPendingMs = 60LL * 60 * 1000;	//人の答えを待つ長さ
inline constexpr std::int64_t kClaimMs = 10LL * 60 * 1000;	//認めてから受け取るまで
inline constexpr std::int64_t kFirstLinkMs = 10LL * 60 * 1000;	//受け取ってからつながるまで。過ぎれば資格を取り消す
inline constexpr std::int64_t kRepeatMs = 2LL * 60 * 1000;	//答えが届かなかった受け取りに、同じ物をもう 1 度返す間
inline constexpr std::int64_t kKeepMs = 90LL * 24 * 60 * 60 * 1000;	//終わった申請を残す長さ
inline constexpr std::size_t kMaxOpen = 20;	//答えを待っている申請の数

//pending   人の答えを待っている
//approved  認めた。申請した相手が受け取るのを待っている
//claimed   渡した。この申請の資格が、その拠点の今の資格
//denied・cancelled・expired  人が断った・申請した相手がやめた・期限が来た
//unused    渡したのに、つながらないまま期限が来たので取り消した
//replaced  同じ拠点の新しい申請に替わった
//revoked   人が取り消した
enum class State { pending, approved, claimed, denied, cancelled, expired, unused, replaced, revoked };
const char* state_name(State state);

struct Ask {
	std::string site_id;	//この名前で登録したい
	std::string name;	//人に見せる名前
	std::string platform;
	std::string version;
	std::string poll_challenge;	//どちらも、鍵の SHA-256 の base64url
	std::string claim_challenge;
};
//形が合わなければ理由の語
std::optional<std::string> wrong_with(const Ask& ask);

struct Join {
	std::string id;
	std::string site_id;
	std::string name;
	std::string platform;
	std::string version;
	std::string scope;
	std::string code;	//申請した側の画面に出す確認の番号。人が見比べて入れる。画面の一覧には出さない
	State state = State::pending;
	std::int64_t created_at = 0;
	std::int64_t expires_at = 0;	//pending・approved・claimed (つながる前) の期限
	std::string decided_by;
	std::int64_t decided_at = 0;
	std::int64_t claimed_at = 0;
	std::int64_t connected_at = 0;	//受け取った資格で初めてつながった時
	std::string ended_by;
	std::int64_t ended_at = 0;
};

//本人画面の読取専用投影。番号・申請 ID・資格・判断履歴を読み出さない。
struct PendingView {
	std::string site_id, name, platform, version;
	std::int64_t expires_at;
	bool replaces;
	std::string id;
};

struct Claimed {
	Join join;
	std::string token;	//秘匿値
	bool again = false;	//同じ受け取りへの、もう 1 度の答え
};

class Book {
public:
	//sites は、この表と同じ DB を開いた登録簿。Book より長く生かす
	Book(lapilli::sqlite::Database db, federation::SitesRepo& sites, org::Clock clock);

	//申請した相手から。できなければ理由の語
	//同じ 2 つの鍵の申請が待っている間にもう 1 度来たら、前の申請をそのまま返す (答えが届かなかった送り直し)
	std::expected<Join, std::string> apply(const Ask& ask);
	std::optional<Join> poll(const std::string& id, std::string_view poll_key);
	//claim_id は、申請した相手が受け取りごとに決める番号。同じ番号の送り直しにだけ、短い間、同じ物を返す
	std::expected<Claimed, std::string> claim(const std::string& id, std::string_view claim_key, std::string_view claim_id);
	bool cancel(const std::string& id, std::string_view poll_key);

	//人から
	std::expected<Join, std::string> approve(const std::string& id, std::string_view code, const std::string& by, std::optional<std::int64_t> until_ms = {});
	bool deny(const std::string& id, const std::string& by);
	//認めた物・渡した物を取り消す。渡した後なら拠点の資格も終わらせ、切るべき拠点を返す ("" は切る物が無い)。できなければ nullopt
	std::optional<std::string> revoke(const std::string& id, const std::string& by);
	std::optional<Join> find(const std::string& id);
	std::vector<PendingView> pending_view(std::int64_t now);
	std::vector<Join> list();	//新しい順。100 件まで
	//その名前の拠点が、申請と別の方法で登録してあるか。そうなら認められない
	bool taken(const std::string& site_id) const;

	//申請から入った拠点がつながった
	void connected(const std::string& site_id);
	//期限を片付ける。資格を取り消した拠点を返す
	std::vector<std::string> sweep();

private:
	void expire(org::Tx& tx) const;

	org::Store store_;
	federation::SitesRepo& sites_;
	org::Clock clock_;
};

} // namespace concordia::federation_join
