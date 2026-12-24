// Domain: http-interface
// ナレッジフローの口 (計画の決定 71、P9-13)
//   GET  /v1/admin/knowledge-channels                 監視先と自動受付の設定 (TS 版 src/api/knowledge-channels.ts)
//   POST /v1/admin/knowledge-channels                 {target, enabled} 監視先の登録・解除
//   PUT  /v1/admin/knowledge-channels/auto-receive    {enabled}
//   GET  /v1/knowledge-flow/review                    記事レビューの画面 (TS 版は別のプロセスの 127.0.0.1:8787)
//   GET  /v1/knowledge-flow/articles                  同じ中身の JSON
//   POST /v1/knowledge-flow/articles/:id/{adopt|skill|skip|retry}
//   GET  /v1/knowledge-flow/articles/:id/{knowledge|procedure|skill}.md
//   POST /v1/knowledge-flow/deliveries/:seq/retry     断られた返信をもう一度送る
// 読むのは管理者か公開側でない loopback、書くのは管理トークン。旗が切なら書く口は 503 knowledge_flow_disabled。
// Thread-safety: 関数だけ
#pragma once
#include "http/access.hpp"
#include "org/store.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct KnowledgeRouteDeps {
	org::Store* store = nullptr;	//無ければ 503 knowledge_flow_unavailable
	bool enabled = false;	//CONCORDIA_KNOWLEDGE_FLOW=1
	org::Clock clock;
	std::function<std::string()> notice;	//画面の上に出す知らせ (AI が使えない理由など)
};

std::optional<lapilli::http::ServerResponse> handle_knowledge(const KnowledgeRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
