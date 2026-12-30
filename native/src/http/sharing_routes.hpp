// Domain: http-interface
// 組織の辞書のうち、文面の編集・配布・セットアップの口 (計画の決定 71)。組織モードだけで、読むのは管理者か公開側でない loopback、
// 書くのは管理トークンと CONCORDIA_ORG_WRITE=1 (ルールとスキルの辞書と同じ)。
//   /v1/admin/inject-manuals[/:kind]・/v1/admin/inject-sources[/:id[/history…|/restore]]  差し込みの文 (http/inject_routes.cpp。TS 版 src/api/inject-{manuals,sources}.ts)
//   /v1/use-cases …  ユースケースと人の訂正 (http/use_case_routes.cpp。TS 版 src/api/use-cases.ts)
//   GET /v1/setup・/v1/developer-tools/{catalog|commands|scripts[/projects]}・/v1/library[/content|/archived]
//     辞書にある物から作る一覧 (http/setup_routes.cpp。TS 版 src/api/{setup,developer-tools,library}.ts)
//   /v1/dictionary[/:kind/:name[/versions/:version|/restore]]・GET /v1/dictionary/installs  配る物の版と、誰がどの版か (http/sharing_routes.cpp。C++ 版だけ)
//   GET /v1/nexus/dictionary[/:kind/:name/:version]・POST /v1/nexus/dictionary/installs  Nexus の口 (http/sharing_nexus_routes.cpp。
//     名乗りは /v1/nexus/* と同じ。約束は spec/feature/nexus-cc-dictionary.md)
// Thread-safety: thread-safe (org::Store が守る)
#pragma once
#include "federation/sites_repo.hpp"
#include "http/access.hpp"
#include "org/store.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace concordia::http {

struct SharingRouteDeps {
	bool org_mode = false;
	bool write_enabled = false;
	org::Store* store = nullptr;	//無ければ 503 dictionary_unavailable
	org::Clock clock;
	federation::SitesRepo* sites = nullptr;	//無ければ Nexus の口は 503 nexus_unavailable
	std::function<std::vector<std::pair<std::string, std::string>>()> projects;	//登録のあるプロジェクト (コードと名前)
	std::string base_url;	//セットアップの案内に載せる Cc の場所
};

//管理と画面の口
std::optional<lapilli::http::ServerResponse> handle_sharing(const SharingRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);
//path が /v1/nexus/dictionary の下なら答える。/v1/nexus の他の口より先に呼ぶ
std::optional<lapilli::http::ServerResponse> handle_nexus_dictionary(const SharingRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

namespace sharing {

using Parts = std::vector<std::string>;
//守りを通した後の本体 (handle_sharing から呼ぶ)。parts はその口の下の道
std::optional<lapilli::http::ServerResponse> inject_manuals(const SharingRouteDeps& deps, const lapilli::http::ServerRequest& request, const Parts& parts);
std::optional<lapilli::http::ServerResponse> inject_sources(const SharingRouteDeps& deps, const lapilli::http::ServerRequest& request, const Parts& parts);
std::optional<lapilli::http::ServerResponse> use_cases(const SharingRouteDeps& deps, const lapilli::http::ServerRequest& request, const Parts& parts);
std::optional<lapilli::http::ServerResponse> setup(const SharingRouteDeps& deps, const lapilli::http::ServerRequest& request, const Parts& parts);
std::optional<lapilli::http::ServerResponse> developer_tools(const SharingRouteDeps& deps, const lapilli::http::ServerRequest& request, const Parts& parts);
std::optional<lapilli::http::ServerResponse> library(const SharingRouteDeps& deps, const lapilli::http::ServerRequest& request, const Parts& parts);

std::optional<std::string> query_value(const lapilli::http::ServerRequest& request, std::string_view name);
//明らかな鍵の形があれば 400 {"error":"secret_in_content","detail":{reason, line}}
std::optional<lapilli::http::ServerResponse> secret_rejection(const lapilli::Json& value);
//差し込みとルールとテンプレートの今の中身を版にする (書く旗が切なら何もしない)
void sync_now(const SharingRouteDeps& deps, const std::string& actor);

} // namespace sharing

} // namespace concordia::http
