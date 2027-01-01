// Domain: federation
// 連合の口と台帳を env から組み立てる (TS 版 src/federation/runtime.ts のうち管制のタスク配分の分)。
//   CONCORDIA_FEDERATION_LISTEN=1                 口を立てる (既定は立てない)
//   CONCORDIA_FEDERATION_LISTEN_PORT              口のポート。必須 (暗黙の既定ポートで外の面を立てない)
//   CONCORDIA_FEDERATION_LISTEN_HOST              既定 127.0.0.1
//   CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE=1       接続元の制限 (loopback / tailnet) を外す
//   CONCORDIA_FEDERATION_DEDICATED_RUNNERS        組織の専用ランナーとして扱う拠点 ID (カンマ区切り)
//   CONCORDIA_DB_PATH                             拠点の登録簿 (federation_sites) と台帳 (federation_tasks) の DB。必須
//   CONCORDIA_SECRET_KEY / ./concordia.secret.key トークンを復号する鍵 (TS 版と同じ鍵)。C++ 版は鍵を作らない
// TS 版は口の設定を DB (設定画面) からも読むが、C++ 版は env だけ (計画の決定 20)。
#pragma once
#include "federation/listener.hpp"
#include "federation/sites_repo.hpp"
#include "federation/task_ledger.hpp"
#include "federation/task_store.hpp"

#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace concordia::federation {

class FederationConfigError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct FederationEnv {
	std::string host = "127.0.0.1";
	std::uint16_t port = 0;
	bool allow_any_remote = false;
	std::vector<std::string> dedicated_runner_ids;
};

using EnvLookup = std::function<std::optional<std::string>(const char* name)>;

//CONCORDIA_FEDERATION_LISTEN=1 でなければ nullopt。ポートが無い・不正なら FederationConfigError
std::optional<FederationEnv> read_federation_env(const EnvLookup& env);

//セッションの会話 (決定 83) の中継へのつなぎ。口の糸から呼ぶ (on_disconnected は、失効させた糸からも来る)
struct ChatPort {
	std::function<void(const std::string& site_id)> on_connected;	//つながり直しと、新しい接続への置き換えでも呼ぶ
	std::function<void(const std::string& site_id, const Frame& frame)> on_frame;	//失効した拠点の分は渡さない
	std::function<void(const std::string& site_id)> on_disconnected;
};

//接続の申請 (federation_join) へのつなぎ。公開の入り口から入れるのは、申請から入った拠点だけ
struct JoinPort {
	std::string host;	//公開の名前
	std::uint16_t port = 0;	//公開の WSS を受ける 127.0.0.1 のポート
	std::function<void(const std::string& site_id)> on_connected;	//申請から入った拠点がつながった。口の糸から呼ぶ
};

//Thread-safety: thread-safe (送信と台帳は、口・見回りの糸から呼べる)。例外は set_chat_port・set_join_port・start・stop で、持ち主の 1 本の糸から呼ぶ。再入: stop を見回りの中から呼ばない (自分の糸を待つ)
class FederationRuntime {
public:
	//tasks は台帳の置き場。無ければメモリだけ
	FederationRuntime(FederationEnv env, std::unique_ptr<SitesRepo> sites, std::function<void(const std::string&)> log, std::string hq_version,
		std::unique_ptr<TaskStore> tasks = nullptr);
	~FederationRuntime();
	FederationRuntime(const FederationRuntime&) = delete;
	FederationRuntime& operator=(const FederationRuntime&) = delete;

	//会話の中継をつなぐ。start の前にだけ呼べる。つながなければ、会話のフレームは静かに捨てる
	void set_chat_port(ChatPort port);
	//接続の申請を受ける。start の前にだけ呼べる
	void set_join_port(JoinPort port);
	std::uint16_t public_port() const { return listener_->public_port(); }
	//申請から入った拠点が、つながってから申告した空きの数。申告が無ければ nullopt
	std::optional<int> declared_capacity(const std::string& site_id) const;
	//拠点へフレームを送る。つながっていなければ false
	bool send(const std::string& site_id, const Frame& frame) { return listener_->send(site_id, frame); }
	//口を開き、期限切れの見回り (5 秒ごと) を始める。実際のポートを返す
	std::uint16_t start();
	void stop();
	TaskLedger& ledger() { return *ledger_; }
	SitesRepo& sites() { return *sites_; }
	std::vector<std::string> connected_sites() const { return listener_->connected_sites(); }
	//失効した拠点の接続を切る (つながっていなければ何もしない)
	void disconnect_site(const std::string& site_id) { listener_->disconnect(site_id, ErrorCode::Revoked); }

private:
	FederationEnv env_;
	std::unique_ptr<SitesRepo> sites_;
	std::unique_ptr<TaskStore> tasks_;	//ledger_ より長く生かす
	std::function<void(const std::string&)> log_;
	ChatPort chat_;	//start の後は変えない
	JoinPort join_;	//同上
	mutable std::mutex declared_mutex_;
	std::map<std::string, int> declared_;	//申請から入った、つながっている拠点だけ
	std::unique_ptr<FederationListener> listener_;
	std::unique_ptr<TaskLedger> ledger_;
	std::thread ticker_;
	std::mutex tick_mutex_;
	std::condition_variable tick_cv_;
	bool stopping_ = false;
	bool started_ = false;
};

//env から組み立てる。口を立てないなら nullptr。設定・鍵・DB の不備は FederationConfigError
std::unique_ptr<FederationRuntime> create_federation_runtime(const EnvLookup& env, std::function<void(const std::string&)> log,
	std::string hq_version, const std::string& key_file);

} // namespace concordia::federation
