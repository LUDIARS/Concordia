// Domain: custom-frontend
// @spec カスタマイズドフロントエンド / 4. つなぐ前の確かめと、管理者の画面・6. 認証と権限・7. ワークフローとループの作り方
// Cc の側の画面と口。どれも Cc の今ある入口 (http/access) を通った後に答える。
//   GET  /fronts                     登録・だれがつないでいるか・下書き。中身は下の口から読む
//   GET  /fronts/authorize           個人の画面に自分の範囲を使わせるかを、本人に聞く。POST で答える
//   GET  /v1/admin/fronts            上の画面の中身
//   POST /v1/admin/fronts            画面を登録する (承認待ちになる)
//   POST /v1/admin/fronts/:id/{approve|stop|key}・/connections/:id/disconnect・/people/revoke・/drafts/:id/{adopt|decline}
// 読むのは管理者か、公開側でない loopback。書くのと許すのは、公開ホストで Cernere にログインした owner / admin が、同じオリジンの画面から送った時だけ。
// クライアントの鍵と Cc の AI には、どれも使わせない。
// Thread-safety: thread-safe。渡した物は、作った口より長く生かす
#pragma once
#include "custom_frontend/gate.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <map>
#include <mutex>
#include <string>
#include <string_view>

namespace concordia::custom_frontend {

class Screens {
public:
	struct Options {
		std::string front_url;	//個人の画面がつなぐ公開の URL
		bool loops_page = false;	//上の帯に出す道
		bool operations_page = false;
		bool joins_page = false;
		std::function<std::int64_t()> now_ms;
	};
	Screens(Options options, Book& book, Gate& gate, WorkflowPort workflows) : options_(std::move(options)), book_(book), gate_(gate), workflows_(std::move(workflows)) {}

	static bool owns(std::string_view path);
	lapilli::http::ServerResponse handle(const lapilli::http::ServerRequest& request, const http::RequestContext& context);

private:
	Json view(const http::RequestContext& context);
	lapilli::http::ServerResponse write(const lapilli::http::ServerRequest& request, const std::string& by, const std::vector<std::string>& parts);
	lapilli::http::ServerResponse adopt(const std::string& id, const std::string& by);
	lapilli::http::ServerResponse authorize(const lapilli::http::ServerRequest& request, const http::RequestContext& context);

	Options options_;
	Book& book_;
	Gate& gate_;
	WorkflowPort workflows_;
	std::mutex adopting_;	//同じ下書きを 2 度採用しない
};

//GET /fronts の HTML と Content-Security-Policy
std::string fronts_page(bool loops, bool operations, bool joins);
std::string fronts_policy();

} // namespace concordia::custom_frontend
