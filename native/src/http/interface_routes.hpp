// クライアントの鍵の管理の口と、鍵の付いた要求の関所 (計画の決定 81、spec/feature/cc-interfaces.md)。
//   GET|POST /v1/admin/interface-clients・POST /v1/admin/interface-clients/:id/revoke・GET /v1/admin/interface-clients/calls  管理トークン
//   GET /v1/interfaces/self  鍵の名前と、使える操作の名前
// 関所: ヘッダー x-concordia-client-token の付いた要求は、操作の一覧に照らして通す。旗 CONCORDIA_INTERFACES が切なら 503。
// Thread-safety: 状態を持たない。
#pragma once
#include "http/access.hpp"
#include "interfaces/clients.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

inline constexpr std::string_view kClientTokenHeader = "x-concordia-client-token";

struct InterfaceRouteDeps {
	interfaces::ClientStore* store = nullptr;	//DB が無ければ空
	bool enabled = false;
	std::function<void(const std::string&)> log;
};

std::optional<lapilli::http::ServerResponse> handle_interfaces(const InterfaceRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

//鍵の付いた要求なら、通してよいかを決めて next を呼ぶ。鍵が無ければ nullopt
std::optional<lapilli::http::ServerResponse> pass_client(const InterfaceRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context,
	const std::function<lapilli::http::ServerResponse(const RequestContext&)>& next);

} // namespace concordia::http
