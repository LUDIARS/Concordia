// Domain: service-deployed-notify
// 配備とリリースの知らせの I/O の側 (P7g)。TS 版の次の写し:
//   - src/bootstrap/core.ts の serviceDeployed・releasePublished・packageUpdates の組み立て (本社の宛先、名前付き webhook、
//     Bot でのチャンネル投稿、Excubitor の鍵の確かめ)
//   - src/deploy/service-deployed-runtime.ts の createDeploymentLookup (登録簿の引き当てと Revisor の差分) と createDeploymentDelivery
//   - src/deploy/release-published-runtime.ts の createReleaseNoticeLookup
//   - src/discord/conn-config.ts の readDiscordSetting (暗号文なら復号、読めなければ未設定)
//   - src/deploy/self-deployment.ts (Cc 自身の版が変わっていれば配備の知らせを 1 回)
// 子会社の宛先 (subsidiaryChannel) は組織の登録簿から候補を引く (P9、計画の決定 60)。バウンティの節は P9。
// Bot でのチャンネル投稿は TS 版の DB の Bot のトークンではなく、env で決めた notify::DiscordRest を使う (決定 30 と同じ)。
// 名前付き webhook の URL は TS 版と同じく discord_config / slack_config の deploy_webhook_url_enc を送るときにだけ復号する。
#pragma once
#include "deploy/ledgers.hpp"
#include "deploy/notices.hpp"
#include "notify/discord_config.hpp"
#include "notify/discord_rest.hpp"
#include "projects/registry.hpp"
#include "shared/secret_box.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace concordia::deploy {

//discord_config のキー (TS 版と同じ)
inline constexpr const char* kDeployChannelKey = "deploy_notify_channel_id";
inline constexpr const char* kReleaseChannelKey = "release_notify_channel_id";
inline constexpr const char* kDeployWebhookKey = "deploy_webhook_url_enc";
inline constexpr const char* kDispatchTokenKey = "excubitor_dispatch_token";
//TS 版のチャットの "system" に当たるチャンネル (Discord の meta の system_channel_id)
inline constexpr const char* kSystemChannelKey = "system_channel_id";

//TS 版 readDiscordSetting。値が無い・空・復号できなければ nullopt。平文はそのまま (書き戻さない)
std::optional<std::string> read_discord_setting(const std::optional<std::string>& stored, const shared::SecretBox* box);

//Excubitor の鍵の確かめ (TS 版の authorize)。鍵 (discord_config の excubitor_dispatch_token、平文のまま比べる) があれば
//x-excubitor-token と同じときだけ通す。鍵が無ければ待ち受けが loopback のときだけ通す。
//C++ 版は鍵が無いとき公開側から来た要求も断る (TS 版は待ち受けの host だけを見た)
bool authorize_excubitor(const std::optional<std::string>& presented, const std::optional<std::string>& expected, bool loopback_host, bool public_side);

//Revisor の GET /v1/repositories/:id/changes の答えから本文に使う分を読む (形が違えば nullopt)
std::optional<RevisorChanges> parse_revisor_changes(const lapilli::Json& body);

//Revisor の差分を 2 回の要求で引く (TS 版 createDeploymentLookup の changes)。読めなければ nullopt (throw しない)
using HttpFetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
std::optional<RevisorChanges> fetch_revisor_changes(const HttpFetch& fetch, const std::string& base_url, const std::string& repository,
	const std::string& from, const std::string& to);

//名前付き webhook へ 1 通 (TS 版 createDeploymentDelivery の post)。Slack は {text}、Discord は {content, allowed_mentions:{parse:[]}}。
//送れなければ throw ("deployment webhook rejected request (<status>)")。リダイレクトはたどらない
void post_webhook(const HttpFetch& fetch, const std::string& url, const std::string& content, bool slack);

struct DeployRuntimeOptions {
	//discord_config (宛先のチャンネルと鍵)。必須
	notify::DiscordConfigRepository* discord_config = nullptr;
	//slack_config の生の値 (key → 値、暗号化したまま)。表が無ければ nullopt を返す
	std::function<std::optional<std::string>(const std::string& key)> slack_config;
	const shared::SecretBox* box = nullptr;
	//Bot の REST (CONCORDIA_DISCORD_ENABLED=1 のとき)。無ければチャンネル投稿は "Discord bot token is not configured"
	const notify::DiscordRest* rest = nullptr;
	//登録簿 (無ければ登録の行が無いものとして本社だけへ)
	const projects::ProjectCodesRepository* projects = nullptr;
	DeployLedgers* ledgers = nullptr;
	//子会社の通知先 (組織の登録簿。無ければ子会社へは配らない)
	SubsidiaryCandidates subsidiaries;
	//子会社の Bot のトークンで送る REST。無ければ子会社のチャンネルへは送れない
	std::function<notify::DiscordRest(const std::string& token)> rest_for_token;
	//Revisor の http://127.0.0.1:<port> (引けなければ throw)
	std::function<std::string()> revisor_base_url;
	HttpFetch fetch;
	std::function<void(const std::string&)> log;
};

class DeployNoticeRuntime {
public:
	explicit DeployNoticeRuntime(DeployRuntimeOptions options);

	//配備で直ったバグ報告の節 (バグバウンティが組み上がってから、起動の前に 1 回だけ)
	void set_resolved_reports(decltype(DeploymentLookup::resolved_reports) resolve) { resolved_reports_ = std::move(resolve); }

	//x-excubitor-token の照合に使う鍵
	std::optional<std::string> dispatch_token() const;

	//POST /v1/events/service-deployed の中身
	DeploymentOutcome service_deployed(const ServiceDeployedEvent& event);
	//POST /v1/events/release-published の中身
	ReleaseOutcome release_published(const ReleasePublishedEvent& event);
	//デプロイ通知のチャンネルが決まっているか (パッケージ更新は無ければ 503 not_configured)
	bool deploy_channel_configured() const;
	//POST /v1/events/package-updates の中身
	PackageUpdateOutcome package_updates(const PackageUpdateEvent& event);

	//Cc 自身の配備 (TS 版 reportSelfDeployment)。前回の版と違えば service_deployed と同じ道で配る。配ったら true
	bool report_self_deployment(const std::optional<std::string>& current_hash, const std::string& version, const std::string& started_at);

	//デプロイ通知のチャンネルへ 1 通 (確認の結果などに使う)。送れなければ throw
	void post_deploy_channel(const std::string& content) const;
	//TS 版のチャットの "system" に当たるチャンネルへ 1 通 (checkout 前進の deploy の記録)。チャンネルが無ければ false (送らない)
	bool post_system_channel(const std::string& content) const;
	//ほかのサービスからの知らせを、管制のチャンネルへ 1 回だけ出す。届かなければ throw (同じ notice_id で送り直せる)
	enum class ServiceNotice { Delivered, Duplicate, Unconfigured };
	ServiceNotice service_notice(const std::string& sender, const std::string& sender_name, const std::string& notice_id, const std::string& text);

	std::vector<NotifyTarget> hq_deploy_targets() const;
	std::vector<NotifyTarget> hq_release_targets() const;
	DeliveryPorts deploy_ports() const;
	DeliveryPorts release_ports() const;

private:
	std::optional<std::string> discord_setting(const std::string& key) const;
	std::optional<std::string> webhook_url(const std::string& name) const;
	//子会社の Bot で送る。Bot が無い・復号できなければ本社の Bot (TS 版 resolveSubsidiaryBotToken)
	void post_subsidiary_channel(const std::string& channel_id, const std::optional<std::string>& bot_token_enc, const std::string& content) const;
	void post_channel(const std::string& key, const std::string& label, const std::string& content) const;
	DeploymentLookup deployment_lookup() const;
	void warn(const std::string& message) const;

	DeployRuntimeOptions options_;
	decltype(DeploymentLookup::resolved_reports) resolved_reports_;
};

//package.json の version (無ければ "dev"。TS 版の npm_package_version ?? "dev" の代わり)
std::string read_package_version(const std::string& package_json_path);

} // namespace concordia::deploy
