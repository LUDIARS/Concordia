// Domain: http-interface
// Nexus が拠点のトークンで名乗る口の守り (spec/feature/nexus-cc-intake.md 第 1 章)。受ける口は全部これを通す。
//   公開側 → 403 not_public、loopback・tailnet でない接続元 → 403 remote_not_allowed、連合の口が無い → 503 nexus_unavailable、
//   ヘッダーが無い・合わない・失効した拠点 → 401 unauthorized
// Thread-safety: 状態を持たない関数だけ (SitesRepo は自分で守る)。
#pragma once
#include "federation/sites_repo.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace concordia::http {

inline constexpr std::string_view kNexusSiteHeader = "x-concordia-site-id";

//名乗った拠点 ID。断るなら応答
struct NexusCaller {
	std::optional<std::string> site_id;
	std::optional<lapilli::http::ServerResponse> rejection;
};
NexusCaller authenticate_nexus(federation::SitesRepo* sites, const lapilli::http::ServerRequest& request, const RequestContext& context);

//400 {"error":"invalid_body","detail":<場所と理由>}
lapilli::http::ServerResponse invalid_report(const std::string& detail);

} // namespace concordia::http
