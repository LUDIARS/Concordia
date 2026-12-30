// Domain: line-webhook-relay
// LINE の中継を起動の形にまとめる (TS 版 src/bootstrap/core.ts の lineWebhook と src/app.ts の登録にあたる部分)。
// env CONCORDIA_LINE_WEBHOOK=1 のときだけ立てる (既定は無効)。TS 版と同じ DB (CONCORDIA_DB_PATH) の
// schema_meta (サービスの登録 `services.line_webhook_targets`・秘密値) と line_talk_links を、TS 版と同じ鍵
// (CONCORDIA_SECRET_KEY か ./concordia.secret.key。C++ 版は鍵を作らない) で読み書きする。
// /hooks/line/... の要求は Access (公開ホストの SSO) を通さず、専用の作業の列で答える (LINE-WH-INV-01)。
// LINE の API の場所は試験用に CONCORDIA_LINE_API_BASE で変えられる (https か http://127.0.0.1:<port> だけ)。
#pragma once
#include "http/slow_lane.hpp"
#include "line_webhook/hub.hpp"
#include "line_webhook/secrets.hpp"
#include "line_webhook/talk_links.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::line_webhook {

inline constexpr const char* kEnableEnv = "CONCORDIA_LINE_WEBHOOK";
inline constexpr const char* kApiBaseEnv = "CONCORDIA_LINE_API_BASE";

class LineConfigError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

using EnvLookup = std::function<std::optional<std::string>(const char* name)>;
using Log = std::function<void(const std::string& line)>;

struct LineWebhookEnv {
	std::string api_base = std::string(kLineApiBase);
};

//CONCORDIA_LINE_WEBHOOK=1 でなければ nullopt。API の場所の形が違えば LineConfigError
std::optional<LineWebhookEnv> read_line_webhook_env(const EnvLookup& env);

//LINE の API の場所 (CONCORDIA_LINE_API_BASE、無ければ https://api.line.me)。形が違えば LineConfigError。
//お知らせの push (Discord のチャット中継) も同じ場所を使う
std::string read_line_api_base(const EnvLookup& env);

class Runtime {
public:
	Runtime(std::unique_ptr<SettingsStore> settings, std::unique_ptr<TalkLinkStore> talk_links, const LineWebhookEnv& config, Log log);
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;
	~Runtime();

	SettingsStore& settings() { return *settings_; }
	TalkLinkStore& talk_links() { return *talk_links_; }
	const LineHub& hub() const { return *hub_; }
	//サービスの登録 (要求ごとに読む。読めなければ無し)
	std::vector<Target> targets();
	//設定 services.line_webhook_targets の生値 (復号したもの)
	std::optional<std::string> targets_setting();
	//JSON 配列の文字列にして暗号化して書く (TS 版 writeTargetsSetting と同じ)
	void write_targets_setting(const std::vector<std::string>& entries);

	///hooks/line/... を作業の列で答え、それ以外は next へ渡す (SSO を通さない)
	lapilli::http::Handler wrap(lapilli::http::Handler next);
	//作業の列を止める (待っている要求は答えてから)
	void stop();

private:
	std::unique_ptr<SettingsStore> settings_;
	std::unique_ptr<TalkLinkStore> talk_links_;
	std::unique_ptr<LineHub> hub_;
	Log log_;
	http::SlowLane lane_;
};

//env を読んで組み立てる。無効なら nullptr。必要なもの (DB・鍵) が欠ければ LineConfigError
std::unique_ptr<Runtime> create_runtime(const EnvLookup& env, Log log, const std::string& key_file);

} // namespace concordia::line_webhook
