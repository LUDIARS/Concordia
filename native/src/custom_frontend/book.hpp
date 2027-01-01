// Domain: custom-frontend
// @spec カスタマイズドフロントエンド / 4. つなぐ前の確かめと、管理者の画面・6. 認証と権限
// 個人の画面の登録簿。正本は管制の DB。
//   画面 (front_apps)        だれの・どの種類の画面に、何を許したか。承認されるまで、何も読めない
//   資格 (front_passes)      画面に渡した短い資格と、更新の資格。残すのは SHA-256 だけ
//   接続 (front_connections) いまつないでいる画面と、終わった接続。管理者の画面の一覧はここから作る
//   操作 (front_acts)        同じ requestId を 1 回しか行わないための控え
//   下書き (front_drafts)    画面が出したワークフローの定義。人が採用するまで、何も動かない
// 認可コード (1 分・1 回) だけはメモリに持つ。
// Thread-safety: thread-safe。DB を使えなければ throw する
#pragma once
#include "custom_frontend/contract.hpp"
#include "org/store.hpp"

#include <expected>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::custom_frontend {

inline constexpr const char* kConnectorClient = "cc-claude";	//Claude のコネクタの client_id。利用者がコネクタを足す時に入れる
inline constexpr const char* kConnectorCallback = "https://claude.ai/api/mcp/auth_callback";
inline constexpr std::int64_t kCodeMs = 60'000;
inline constexpr std::int64_t kAccessMs = 15LL * 60'000;
inline constexpr std::int64_t kSitePassMs = 12LL * 60 * 60'000;
inline constexpr std::int64_t kConnectorPassMs = 30LL * 24 * 60 * 60'000;
inline constexpr std::int64_t kRefreshGraceMs = 30'000;	//答えが届かず送り直された更新を、盗まれた物と取り違えない間
inline constexpr std::int64_t kIdleMs = 60LL * 60'000;	//この間使わなかった接続は終わらせる
inline constexpr std::int64_t kKeepMs = 90LL * 24 * 60 * 60'000;	//終わった接続・資格・操作の控えを残す長さ

//artifact  Claude の Artifact。claude.ai のコネクタ (MCP) を通って来る。画面の名は自己申告
//site      静的な画面。ブラウザが直接つなぎ、発信元 (Origin) で確かめる
//relay     サーバ側を持つ画面 (ChatGPT の Sites など)。そのサーバ側がつなぐ。画面の鍵で資格を受け、読めるのは資格を許した本人の範囲だけ
enum class Kind { artifact, site, relay };
enum class AppState { waiting, approved, stopped };
const char* kind_name(Kind kind);
const char* state_name(AppState state);

struct App {
	std::string id;
	std::string name;
	Kind kind = Kind::artifact;
	std::string owner;	//Cernere の利用者 ID
	bool shared = false;	//持ち主のほかの人も使えるか
	std::string origin;	//site と relay
	std::string redirect;	//site と relay
	std::vector<std::string> grants;
	bool keyed = false;	//relay の鍵を作ってある
	AppState state = AppState::waiting;
	std::int64_t created_at = 0;
	std::string decided_by;
	std::int64_t decided_at = 0;

	[[nodiscard]] bool usable_by(const std::string& user) const { return owner == user || shared; }
};
struct AppAsk {
	std::string name;
	Kind kind = Kind::artifact;
	bool shared = false;
	std::string origin;
	std::string redirect;
	std::vector<std::string> grants;
};

//資格の持ち主と、その届く先
struct Pass {
	std::string id;
	std::string user;
	std::string client;	//kConnectorClient か画面の ID
	[[nodiscard]] bool connector() const { return client == kConnectorClient; }
};
struct Issued {
	std::string access;	//秘匿値。どちらも返すのはこの 1 度だけ
	std::string refresh;
	std::int64_t access_ms = kAccessMs;
};
struct CodeAsk {
	std::string user;
	std::string client;
	std::string redirect;
	std::string challenge;	//PKCE の S256
};

struct Connection {
	std::string id;
	std::string app;
	std::string user;
	std::string pass;
	std::string page;	//画面が名乗った自分の版。見せるだけ
	std::int64_t connected_at = 0;
	std::int64_t last_seen_at = 0;
};
struct Opened {
	Connection connection;
	std::string session;	//秘匿値。返すのはこの 1 度だけ
};

struct Draft {
	std::string id;
	std::string app;
	std::string user;
	Json body;
	std::string digest;
	std::string state;	//open・adopted・declined
	std::int64_t problems = 0;	//出した時の検査で見つかった、直す所の数
	std::int64_t created_at = 0;
	std::string decided_by;
	std::int64_t decided_at = 0;
	std::string uid;	//採用してできたワークフロー
	std::int64_t rev = 0;
};

class Book {
public:
	Book(lapilli::sqlite::Database db, org::Clock clock);

	//画面。できなければ理由の語
	std::expected<App, std::string> register_app(const AppAsk& ask, const std::string& owner);
	std::optional<App> app(const std::string& id);
	std::vector<App> apps();
	bool approve(const std::string& id, const std::string& by);
	bool stop(const std::string& id, const std::string& by);	//つながっている物も全部終わる
	//relay の鍵。返すのはこの 1 度だけ。作り直すと、前の鍵で受けた資格は全部終わる。持ち主でない・relay でない・承認されていないなら空
	std::optional<std::string> new_key(const std::string& id, const std::string& owner);
	//資格を受けてよい相手か。relay なら鍵が合うこと、ほかは鍵を持たないこと
	bool client_ok(const std::string& client, const std::string& key);
	//承認された site の発信元か
	bool open_origin(const std::string& origin);

	//資格
	std::string new_code(const CodeAsk& ask);
	std::optional<Issued> redeem(const std::string& code, const std::string& client, const std::string& redirect, const std::string& verifier);
	std::optional<Issued> refresh(const std::string& token, const std::string& client);
	std::optional<Pass> open_pass(std::string_view access);
	bool pass_live(const std::string& id);
	void end_token(const std::string& token);	//access か refresh のどちらでも。知らない物は何もしない
	std::size_t end_person(const std::string& user, const std::string& by);	//終わらせた資格の数
	std::vector<Json> people();	//使える資格を持つ人

	//接続
	Opened connect(const App& app, const Pass& pass, const std::string& page);
	std::optional<Connection> find(std::string_view session, const std::string& pass);
	bool connection_live(const std::string& id);
	void touch(const std::string& id);
	bool disconnect(const std::string& id, const std::string& reason, const std::string& by);
	std::vector<Connection> connections();	//つながっている物。新しい順
	std::vector<Json> ended(std::int64_t limit);

	//操作。同じ鍵が前にあれば done にその答えを入れて返す。答えの無い控えは unknown (いま行っている物は Service が先に分ける)
	struct Act {
		enum class State { fresh, done, unknown, different } state = State::fresh;
		Answer answer;
	};
	Act begin_act(const Connection& who, const std::string& request_id, const std::string& operation, const std::string& input_sha256);
	void finish_act(const Connection& who, const std::string& request_id, const Answer& answer);

	//下書き
	std::expected<Draft, std::string> add_draft(const Connection& who, const Json& body, std::int64_t problems);
	std::optional<Draft> draft(const std::string& id);
	std::vector<Draft> drafts(const std::optional<std::string>& user);
	bool close_draft(const std::string& id, const std::string& state, const std::string& by, const std::string& uid = {}, std::int64_t rev = 0);

	//使わない接続と、古い記録を片付ける
	void sweep();

private:
	struct Code {
		CodeAsk ask;
		std::int64_t expires_at = 0;
	};
	void drop_codes(const std::function<bool(const CodeAsk&)>& which);	//mutex_ を持って呼ぶ
	void end_passes(org::Tx& tx, const std::string& where, const std::vector<Json>& params, const std::string& reason, const std::string& by) const;

	org::Store store_;
	org::Clock clock_;
	std::mutex mutex_;	//codes_。資格を終わらせる間と、コードを資格に替える間も持つ (取り消しの直後に、前のコードから資格ができないように)
	std::map<std::string, Code, std::less<>> codes_;	//SHA-256 → 中身
};

} // namespace concordia::custom_frontend
