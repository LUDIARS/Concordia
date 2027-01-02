// Domain: web-access
// @spec Cernere への自動接続
// 管理者が Concordia を開いて Cernere でログインすると、登録と鍵の受け取りまで済ませる。次からは、ただのログイン。
//  - 鍵は、ブラウザが運ぶ 1 回だけの番号と PKCE の元の値を、Cernere へ直接送って受け取る。ブラウザ・URL・ログには出ない。
//  - ログインした人のセッションは Cernere が持つ。要求ごとに operator.verify で、今も管理者かを確かめる。
//  - 最初につないだ人を覚える。拠点の接続を認めるような、本人だけの操作は、その人だけに許す (is_linker)。
//  - Cernere が資格情報を断ったら (登録を止めた・鍵を作り直した) つながっていない状態に戻り、次のログインでつなぎ直す。
// Thread-safety: thread-safe。通信して待つので、HTTP の I/O の糸から呼ばない (linked だけは待たない)。
#pragma once
#include "web_sso/join_step.hpp"
#include "web_sso/link_store.hpp"
#include "web_sso/project_channel.hpp"
#include "web_sso/session.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::web_sso {

//Cernere が自動接続を知らない (前の版か、止めてある)
class CernereLinkUnsupported : public CernereUnavailable {
public:
	using CernereUnavailable::CernereUnavailable;
};

class CernereLink final : public SessionClient {
public:
	struct Options {
		LinkPlace place;
        std::optional<lapilli::Json> screen_approval;
		std::chrono::milliseconds timeout{10000};
		//テストでは偽物を渡す。既定は lapilli::http::try_fetch
		std::function<std::optional<lapilli::http::ClientResponse>(const lapilli::http::ClientRequest&)> fetch;
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
	};
	CernereLink(lapilli::sqlite::Database db, shared::SecretBox box, Options options);
	~CernereLink() override;

	[[nodiscard]] bool linked() const { return linked_; }
	//この Cernere の利用者が、最初につないだ本人か。つながっていなければ、だれも本人でない
	[[nodiscard]] bool is_linker(const std::string& user_id) const;
	[[nodiscard]] const LinkPlace& place() const { return options_.place; }
	[[nodiscard]] const shared::SecretBox& box() const { return store_.box(); }

	//ブラウザを送る Cernere の画面の URL
	std::string login_url(const std::string& state, const std::string& code_challenge);
	//ブラウザが持ち帰った番号を使い切って入る。first なら、先に登録と鍵の受け取りを済ませる
	LoginResult finish(const std::string& code, const std::string& verifier, bool first);

	//Cloudflare の署名では入らない
	LoginResult login(const std::string& assertion) override;
	EnterpriseSession verify(const std::string& token) override;
    JoinStep check_join(const std::string& cookie, const std::string& id, const std::string& approval_id);

	//つながっていれば今すぐ (失敗は投げる)、まだなら、つながったときに 1 回だけ動かす (失敗は log)
	void when_linked(std::function<void()> start);
	//以後はつながず、when_linked の仕事も始めない。動いている仕事が終わるまで待つ
	void close();

private:
	std::shared_ptr<CernereProjectChannel> channel();
	std::shared_ptr<CernereProjectChannel> open(const LinkCredentials& credentials) const;
	void use(const LinkCredentials& credentials, std::shared_ptr<CernereProjectChannel> next);
    LoginResult entered(const lapilli::Json& result, const std::string& project_key, const std::shared_ptr<CernereProjectChannel>& used);
    EnterpriseSession check_screen(const lapilli::Json& login, const lapilli::Json& current, const std::string& project_key) const;
    struct ScreenSession { std::string cookie, token; lapilli::Json login; std::weak_ptr<CernereProjectChannel> channel; };
    std::optional<ScreenSession> screen_;
	LinkCredentials redeem(const std::string& code, const std::string& verifier, std::string& login_code);
	lapilli::Json ask(const std::string& action, const lapilli::Json& payload);
	static EnterpriseSession session_of(const lapilli::Json& value, const std::string& project_key);
	std::string project_key() const;
	lapilli::Json call(const std::string& method, const std::string& path, const lapilli::Json& body);

	LinkStore store_;
	Options options_;
	std::atomic<bool> linked_{false};
	mutable std::mutex mutex_;	//下の 6 つ
	std::shared_ptr<CernereProjectChannel> channel_;
	std::string project_key_, client_id_, linked_by_, connect_url_;
	std::int64_t connect_url_until_ = 0;
	std::mutex finish_mutex_;	//つなぐのは同時に 1 人
	std::mutex start_mutex_;	//下の 2 つ。仕事を動かす間も持つ
	std::vector<std::function<void()>> waiting_;
	bool closed_ = false;
};

} // namespace concordia::web_sso
