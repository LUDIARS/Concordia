// Domain: federation-join
// @spec 拠点からの接続の申請 / 5. 認める画面
// 接続の申請を、人が見て認める画面とその口。
//   GET  /joins                                       画面。中身は下の口から読む
//   GET  /v1/admin/federation-joins                   申請の一覧。確認の番号は出さない (申請した側の画面で見て、ここに入れる)
//   POST /v1/admin/federation-joins/:id/approve       {code} 認める。番号が違えば 400 wrong_code
//   POST /v1/admin/federation-joins/:id/{deny|revoke} 断る・取り消す (渡した後なら、資格を終わらせて接続も切る)
// 読むのは管理者か、公開側でない loopback。書くのは http::person_on_screen を通った人だけ。自動接続の Cc では、そのうち最初につないだ本人だけ。
// Thread-safety: thread-safe (Book が守る)
#pragma once
#include "federation_join/book.hpp"
#include "http/access.hpp"
#include "web_sso/join_step.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::federation_join {

// The browser never supplies an identity or an authorization decision. Only
// the authenticated project channel may return an individual decision.
using JoinCheck = std::function<web_sso::JoinStep(const std::string& cookie, const std::string& id, const std::string& approval_id)>;

class Screens {
public:
	struct Options {
		std::string url;	//拠点がつなぐ公開の URL。画面に出す
		std::string organization;	//認めてよい人の組織。空なら見ない
		std::function<bool(const std::string& user_id)> is_owner;	//認める・断る・取り消すのは本人だけにする時の、本人か。無ければ、Cc の画面に入れる人ならだれでも
		JoinCheck check_join = {};
		bool loops_page = false;
		bool operations_page = false;
		bool fronts_page = false;
		std::function<std::vector<std::string>()> connected_sites;
		std::function<std::optional<int>(const std::string& site_id)> declared_capacity;
		std::function<void(const std::string& site_id)> disconnect;
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
	};
	Screens(Options options, Book& book) : options_(std::move(options)), book_(book) {}

	static bool owns(std::string_view path);
	lapilli::http::ServerResponse handle(const lapilli::http::ServerRequest& request, const http::RequestContext& context);

private:
	lapilli::Json view(const http::RequestContext& context);

	Options options_;
	Book& book_;
};

//GET /joins の HTML と Content-Security-Policy
std::string joins_page(bool loops, bool operations, bool fronts);
std::string joins_policy();
lapilli::http::ServerResponse pending_page(const std::vector<PendingView>& rows, bool interactive = false);

} // namespace concordia::federation_join
