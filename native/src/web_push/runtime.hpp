// Domain: session-message-webui
// Web Push を起動の形にまとめる (TS 版 src/bootstrap/core.ts の WebPushService.create / start にあたる部分)。
// env CONCORDIA_WEB_PUSH=1 のときだけ立てる (既定は無効)。CONCORDIA_DB_PATH が要る。
//   - 表は TS 版と同じ web_push_config / web_push_subscriptions (repository.hpp)
//   - VAPID の鍵は TS 版と同じく web_push_config から読み、無ければ作って書く。読めない値が入っていれば起動しない
//     (作り直すと今の購読が全部使えなくなるため)
//   - 連絡先 (JWT の sub) は CONCORDIA_WEB_PUSH_SUBJECT (mailto: か https:、既定は TS 版と同じ mailto:concordia@localhost)
//   - 試験用の CONCORDIA_WEB_PUSH_TEST_ENDPOINT_BASE (http://127.0.0.1:<port> だけ) で、その下の押し出し先を許す
// カードが開いた知らせは呼んだ糸を止めないよう、専用の作業の列 (1 本・64 件、満ちたら落としてログに残す) で送る。
#pragma once
#include "control_cards/card.hpp"
#include "http/slow_lane.hpp"
#include "web_push/reminder_fanout.hpp"
#include "web_push/repository.hpp"
#include "web_push/sender.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

namespace concordia::web_push {

inline constexpr const char* kEnableEnv = "CONCORDIA_WEB_PUSH";
inline constexpr const char* kSubjectEnv = "CONCORDIA_WEB_PUSH_SUBJECT";
inline constexpr const char* kTestEndpointBaseEnv = "CONCORDIA_WEB_PUSH_TEST_ENDPOINT_BASE";

class WebPushConfigError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

using EnvLookup = std::function<std::optional<std::string>(const char* name)>;
using Log = std::function<void(const std::string& line)>;

struct WebPushEnv {
	std::string subject = std::string(kDefaultVapidSubject);
	EndpointPolicy policy;
};

//CONCORDIA_WEB_PUSH=1 でなければ nullopt (空・0 も無効)。それ以外の値・連絡先や試験の口の形が違えば WebPushConfigError
std::optional<WebPushEnv> read_web_push_env(const EnvLookup& env);

class Runtime {
public:
	Runtime(std::unique_ptr<WebPushRepository> repo, VapidKeys keys, WebPushEnv config, Log log, Fetch fetch = {});
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;
	~Runtime();

	WebPushRepository& repo() { return *repo_; }
	const EndpointPolicy& policy() const { return config_.policy; }
	//base64url (GET /v1/push/vapid-public-key が配る値)
	const std::string& public_key() const { return public_key_; }

	//カードが開いた (持ち主のカードはその人の購読にだけ送る)。作業の列に積むだけで待たない
	void card_opened(const control_cards::ControlCard& card);
	//購読 (持ち主のある知らせはその人の分) へ送る (呼んだ糸で待つ)
	DeliveryReport notify(const Notification& notification);
	//待っている送信を済ませてから止める
	void stop();

private:
	std::unique_ptr<WebPushRepository> repo_;
	WebPushEnv config_;
	std::string public_key_;
	Log log_;
	WebPushService service_;
	http::SlowLane lane_;
};

//env を読んで組み立てる。無効なら nullptr。DB が無い・鍵が読めない・設定の形が違えば WebPushConfigError
std::unique_ptr<Runtime> create_runtime(const EnvLookup& env, Log log, const std::optional<std::string>& db_path,
	const lapilli::sqlite::OpenOptions& open_options);

} // namespace concordia::web_push
