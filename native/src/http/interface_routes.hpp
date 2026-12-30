// Domain: http-interface
// クライアントの鍵の管理の口と、鍵の付いた要求の関所 (計画の決定 81、spec/feature/cc-interfaces.md)。
//   GET|POST /v1/admin/interface-clients・POST /v1/admin/interface-clients/:id/revoke・GET /v1/admin/interface-clients/calls  管理トークン
//   GET /v1/interfaces/self  鍵 (か会話の資格) の名前と、使える操作の名前
// 関所: ヘッダー x-concordia-client-token の付いた要求は、操作の一覧に照らして通す。旗 CONCORDIA_INTERFACES が切なら 503。
// Web で話している Cc の AI (Nexus のセッション) は、ヘッダー x-concordia-assistant-token の会話ごとの資格で来る。同じ一覧の、AI に渡してよい物だけを、
// 話している本人の見える範囲で通す (spec/feature/cc-assistant-chat.md)。
// Thread-safety: 状態を持たない。
#pragma once
#include "http/access.hpp"
#include "interfaces/assistant_passes.hpp"
#include "interfaces/clients.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

inline constexpr std::string_view kClientTokenHeader = "x-concordia-client-token";
inline constexpr std::string_view kAssistantTokenHeader = "x-concordia-assistant-token";

struct InterfaceRouteDeps {
	interfaces::ClientStore* store = nullptr;	//DB が無ければ空
	bool enabled = false;
	interfaces::AssistantPasses* passes = nullptr;	//Cc の AI との会話が切なら空
	std::function<void(const std::string&)> log;
};

std::optional<lapilli::http::ServerResponse> handle_interfaces(const InterfaceRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

//鍵の付いた要求なら、通してよいかを決めて next を呼ぶ。鍵が無ければ nullopt
std::optional<lapilli::http::ServerResponse> pass_client(const InterfaceRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context,
	const std::function<lapilli::http::ServerResponse(const RequestContext&)>& next);

//この要求の本人から、Cc の AI へ引き継ぐ見える範囲
interfaces::AssistantScope assistant_scope(const lapilli::http::ServerRequest& request, const RequestContext& context);

//会話の資格の付いた要求なら、一覧の AI に渡してよい物だけを、本人の見える範囲で next に渡す。資格が無ければ nullopt。
//next が受け取る要求には、番地 (loopback と tailnet の信用) も見出しも残さない
std::optional<lapilli::http::ServerResponse> pass_assistant(const InterfaceRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context,
	const std::function<lapilli::http::ServerResponse(const lapilli::http::ServerRequest&, const RequestContext&)>& next);

} // namespace concordia::http
