// Domain: http-interface
// /v1/admin/line-webhook — LINE の中継の管理の口 (TS 版 src/line-webhook/admin-route.ts の写し。
// spec/feature/line-webhook-relay.md §管理 API と設定画面)。
//   GET    /channels                              チャネルの一覧 (秘密値は設定済みかどうかだけ)
//   PUT    /channels/:channel/secrets/:field      チャネルの秘密値を書く (channel_secret / channel_access_token)
//   DELETE /channels/:channel/secrets/:field      消す
//   GET    /services                              サービスの一覧 (中継トークン・push トークンは設定済みかどうかだけ)
//   PUT    /services/:service/relay-token         中継トークンを書く
//   DELETE /services/:service/relay-token         消す
//   POST   /services/:service/push-token          push トークンを発行する (平文はこの応答だけ)
//   DELETE /services/:service/push-token          消す
//   PUT    /services/:service/push-enabled        { "enabled": true | false }
//   PUT    /services/:service/keywords            { "keywords": [...] } (設定 services.line_webhook_targets の該当行だけ書き換える)
//   GET    /links                                 トークごとの紐付け (トーク ID は先頭 5 文字だけ)
//   PUT    /links/:id/default                     ふだんの相手にする
//   DELETE /links/:id                             解除
// TS 版は入口の境界だけで守るが、C++ 版は /v1/federation と同じく、読むのは管理者か公開側でない loopback、
// 書くのは管理トークン (x-concordia-admin-token) が一致したときだけにする (TS 版より厳しい)。
#pragma once
#include "http/access.hpp"
#include "line_webhook/secrets.hpp"
#include "line_webhook/talk_links.hpp"
#include "line_webhook/targets.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

struct LineWebhookAdminDeps {
	//無ければ 503 line_webhook_unavailable (CONCORDIA_LINE_WEBHOOK を立てていない)
	line_webhook::SettingsStore* settings = nullptr;
	line_webhook::TalkLinkStore* talk_links = nullptr;
	std::function<std::vector<line_webhook::Target>()> targets;
	//設定 services.line_webhook_targets の生値 (JSON 配列の文字列)
	std::function<std::optional<std::string>()> read_targets_setting;
	std::function<void(const std::vector<std::string>& entries)> write_targets_setting;
};

//path が /v1/admin/line-webhook か その下なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_line_webhook_admin(const LineWebhookAdminDeps& deps,
	const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
