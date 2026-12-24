// Domain: http-interface
// 本人の入口 (TS 版 src/api/{owner-entry,remote-owner-entry}.ts。計画の決定 70、P9-8)。
//   GET /v1/owner-entry/options・POST /v1/owner-entry/{tasks|instructions|session-inputs}  iPhone のウィジェット (x-concordia-widget-caller)
//   POST /v1/remote-owner-entry/instructions・GET /v1/remote-owner-entry/{progress|proposals/:id}  本人のリモート MCP (x-concordia-remote-caller)
// どちらも転送されていない loopback だけで、鍵が Cc に設定されていなければ全部断る。ウィジェットの POST は端末の鍵 (x-concordia-owner-device) も要る。
// POST は request_id ごとに 1 回だけ行い、送り直しには最初の答えを返す。書くのは CONCORDIA_LAUNCH_PROPOSALS=1 のときだけ。
// Cc はセッションを持たないので、セッションの一覧は空、session-inputs は 404。進み具合は連合のタスクの状態 (task) で見せる。
#pragma once
#include "http/access.hpp"
#include "projects/registry.hpp"
#include "proposals/device_keys.hpp"
#include "proposals/service.hpp"

#include <lapilli/http/server.hpp>

#include <optional>

namespace concordia::http {

struct OwnerTask {
	std::string repo_path;
	std::string source_ref;
	std::string title;
	std::string body;
	std::string kind;
	std::optional<std::string> due_at;
};
struct OwnerTaskCreated {
	std::string reference;	//actio:<id>
	std::string repo_path;
	std::string status;
};

struct OwnerEntryRouteDeps {
	bool write_enabled = false;
	std::optional<std::string> widget_token;	//32 文字未満は無いのと同じ
	std::optional<std::string> remote_token;
	proposals::Service* service = nullptr;
	proposals::DeviceKeys* device_keys = nullptr;
	proposals::Once* once = nullptr;
	const projects::ProjectCodesRepository* projects = nullptr;
	//Actio にタスクを作る。だめなら例外
	std::function<OwnerTaskCreated(const OwnerTask&)> create_task;
	//連合のタスクの今の状態。台帳に無ければ nullopt
	std::function<std::optional<lapilli::json::Json>(const std::string& task_id)> federation_task;
};

std::optional<lapilli::http::ServerResponse> handle_owner_entry(const OwnerEntryRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);
//Actio を呼びうる口 (作業の列で答える)
bool owner_entry_needs_lane(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
