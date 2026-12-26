// Domain: http-interface
// P8: Web の画面の配り方 (TS 版 register-web.ts の写し) と、受信箱を空で返す口 (C11)。
// 小さな dist を一時フォルダに作って確かめる (npm の build はしない)。
#include "http/empty_routes.hpp"
#include "http/inbox_routes.hpp"
#include "http/not_ported_routes.hpp"
#include "settings_support.hpp"
#include "web/static_site.hpp"

#include <lapilli/fs.hpp>
#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <filesystem>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <stdlib.h>
#endif

using namespace concordia;
using lapilli::http::ServerRequest;

namespace {

struct TempDist {
	std::filesystem::path base;
	std::filesystem::path dist;
	TempDist() {
		char pattern[] = "/tmp/concordia-p8-XXXXXX";
		base = mkdtemp(pattern);
		dist = base / "dist";
		lapilli::fs::write_file(dist / "index.html", "<!doctype html><title>Cc</title>");
		lapilli::fs::write_file(dist / "assets" / "app-1.js", "console.log(1)");
		lapilli::fs::write_file(dist / "assets" / "app-1.css", "body{}");
		lapilli::fs::write_file(dist / "icon.SVG", "<svg/>");
		lapilli::fs::write_file(dist / "blob.xyz", "raw");
		lapilli::fs::write_file(dist / "docs" / "index.html", "docs");
		lapilli::fs::write_file(base / "secret.txt", "outside");
		std::filesystem::create_symlink(base / "secret.txt", dist / "leak.txt");
	}
	~TempDist() { std::filesystem::remove_all(base); }
};

ServerRequest get(const std::string& path, const std::string& method = "GET", const std::string& query = {}) {
	ServerRequest request;
	request.method = method;
	request.path = path;
	request.query = query;
	return request;
}

std::string header(const lapilli::http::ServerResponse& response, std::string_view name) {
	return lapilli::http::header_value(response.headers, name).value_or("");
}

} // namespace

LAPILLI_TEST("dist のファイルを拡張子の種類で返し、無い道は画面の index.html を返す") {
	TempDist temp;
	const auto site = web::StaticSite::open(temp.dist);
	const auto js = site->serve(get("/assets/app-1.js"));
	LAPILLI_CHECK(js.has_value());
	LAPILLI_CHECK_EQ(js->status, 200);
	LAPILLI_CHECK_EQ(js->body, std::string("console.log(1)"));
	LAPILLI_CHECK_EQ(header(*js, "content-type"), std::string("text/javascript; charset=utf-8"));
	LAPILLI_CHECK_EQ(header(*site->serve(get("/assets/app-1.css")), "content-type"), std::string("text/css; charset=utf-8"));
	LAPILLI_CHECK_EQ(header(*site->serve(get("/icon.SVG")), "content-type"), std::string("image/svg+xml"));
	LAPILLI_CHECK_EQ(header(*site->serve(get("/blob.xyz")), "content-type"), std::string("application/octet-stream"));
	LAPILLI_CHECK_EQ(site->serve(get("/docs/"))->body, std::string("docs"));
	LAPILLI_CHECK_EQ(site->serve(get("/docs"))->body, std::string("docs"));
	LAPILLI_CHECK_EQ(site->serve(get("/assets/app%2D1.js"))->body, std::string("console.log(1)"));
	//画面の側の道 (React Router) は index.html
	const auto page = site->serve(get("/control/cards"));
	LAPILLI_CHECK_EQ(page->body, std::string("<!doctype html><title>Cc</title>"));
	LAPILLI_CHECK_EQ(header(*page, "content-type"), std::string("text/html; charset=UTF-8"));
	LAPILLI_CHECK_EQ(site->serve(get("/"))->body, std::string("<!doctype html><title>Cc</title>"));
	//HEAD は本文なし
	const auto head = site->serve(get("/assets/app-1.js", "HEAD"));
	LAPILLI_CHECK(head->body.empty());
	LAPILLI_CHECK_EQ(header(*head, "content-length"), std::string("14"));
}

LAPILLI_TEST("/v1 と /health と GET 以外は呼ぶ側の 404 へ任せ、root の外へは出ない") {
	TempDist temp;
	const auto site = web::StaticSite::open(temp.dist);
	LAPILLI_CHECK(!site->serve(get("/v1/unknown")).has_value());
	LAPILLI_CHECK(!site->serve(get("/v1")).has_value());
	LAPILLI_CHECK(!site->serve(get("/health")).has_value());
	LAPILLI_CHECK(!site->serve(get("/assets/app-1.js", "POST")).has_value());
	//.. やリンクで外のファイルを読ませない (画面の index.html に落ちる)
	const std::string index = "<!doctype html><title>Cc</title>";
	LAPILLI_CHECK_EQ(site->serve(get("/../secret.txt"))->body, index);
	LAPILLI_CHECK_EQ(site->serve(get("/assets/%2E%2E/%2E%2E/secret.txt"))->body, index);
	LAPILLI_CHECK_EQ(site->serve(get("/leak.txt"))->body, index);
	LAPILLI_CHECK_EQ(site->serve(get("/assets%5C..%5C..%5Csecret.txt"))->body, index);
	LAPILLI_CHECK_EQ(site->serve(get("/index.html%00.js"))->body, index);
	//index.html の無い root は開かない (起動しない)
	LAPILLI_CHECK_THROWS(web::StaticSite::open(temp.dist / "assets"));
	LAPILLI_CHECK_THROWS(web::StaticSite::open(temp.base / "missing"));
}

LAPILLI_TEST("受信箱は TS 版と同じ形で空を返す (C11)") {
	const auto list = http::handle_inbox(get("/v1/inbox", "GET", "client_id=browser-1"));
	LAPILLI_CHECK(list.has_value());
	LAPILLI_CHECK_EQ(list->status, 200);
	LAPILLI_CHECK_EQ(list->body, std::string(R"({"count":0,"active_count":0,"items":[]})"));
	LAPILLI_CHECK_EQ(header(*list, "cache-control"), std::string("no-store"));
	LAPILLI_CHECK_EQ(http::handle_inbox(get("/v1/inbox"))->status, 200);
	const auto bad = http::handle_inbox(get("/v1/inbox", "GET", "client_id=%20%20"));
	LAPILLI_CHECK_EQ(bad->status, 400);
	LAPILLI_CHECK_EQ(bad->body, std::string(R"j({"error":"invalid client_id (query)"})j"));
	LAPILLI_CHECK_EQ(http::handle_inbox(get("/v1/inbox", "GET", "client_id=a%01b"))->status, 400);
	LAPILLI_CHECK_EQ(http::handle_inbox(get("/v1/inbox", "GET", "client_id=" + std::string(129, 'a')))->status, 400);
	LAPILLI_CHECK_EQ(http::handle_inbox(get("/v1/inbox", "GET", "client_id=" + std::string(128, 'a')))->status, 200);
	const auto read = http::handle_inbox(get("/v1/inbox/k1/read", "POST", "client_id=browser-1"));
	LAPILLI_CHECK_EQ(read->status, 503);
	LAPILLI_CHECK_EQ(read->body, std::string(R"({"error":"inbox item state is not available"})"));
	LAPILLI_CHECK_EQ(http::handle_inbox(get("/v1/inbox/k1/snooze", "POST"))->status, 503);
	LAPILLI_CHECK_EQ(http::handle_inbox(get("/v1/inbox/k1/other", "POST"))->status, 404);
	LAPILLI_CHECK(!http::handle_inbox(get("/v1/inboxes")).has_value());
}

LAPILLI_TEST("中身を持たない口は、TS 版で中身が 1 つも無いときと同じ応答を返す (決定 58)") {
	const http::RequestContext local;
	for (const auto& expected : concordia::test::load_fixture("empty_routes.json").at("routes")) {
		const auto target = expected.at("target").get<std::string>();
		const auto mark = target.find('?');
		const auto got = http::handle_empty(get(target.substr(0, mark), "GET", mark == std::string::npos ? std::string() : target.substr(mark + 1)), local);
		LAPILLI_CHECK(got.has_value());
		LAPILLI_CHECK_EQ(target + " " + std::to_string(got->status), target + " " + std::to_string(expected.at("status").get<int>()));
		LAPILLI_CHECK(concordia::test::same(lapilli::json::parse(got->body), expected.at("body"), target));
	}
	http::RequestContext outside;
	outside.public_side = true;
	const auto refused = http::handle_empty(get("/v1/instructions/history"), outside);
	LAPILLI_CHECK_EQ(refused->status, 403);
	LAPILLI_CHECK_EQ(lapilli::json::parse(refused->body).at("error").at("code").get<std::string>(), std::string("local_only"));
	//書き込みと、名前の先頭が同じだけの道は取らない。声の口は書き込みも Io の行き先が無いと答える
	LAPILLI_CHECK(!http::handle_empty(get("/v1/sessions", "POST"), local).has_value());
	LAPILLI_CHECK(!http::handle_empty(get("/v1/stats"), local).has_value());
	LAPILLI_CHECK(!http::handle_empty(get("/v1/instructions"), local).has_value());
	LAPILLI_CHECK_EQ(http::handle_empty(get("/v1/io/utterances", "POST"), local)->status, 503);
	LAPILLI_CHECK_EQ(http::handle_empty(get("/v1/sessions", "GET", "offset=1e300"), local)->status, 200);
}

LAPILLI_TEST("写さない口は理由付きの 404、表に無い道と似た名前の道は呼ぶ側に任せる (§5)") {
	const auto spawn = http::handle_not_ported(get("/v1/admin/spawn-session", "POST"));
	LAPILLI_CHECK(spawn.has_value());
	LAPILLI_CHECK_EQ(spawn->status, 404);
	const auto body = lapilli::json::parse(spawn->body);
	LAPILLI_CHECK_EQ(body["error"].get<std::string>(), std::string("not_ported"));
	LAPILLI_CHECK(body["detail"].get<std::string>().find("does not launch") != std::string::npos);
	LAPILLI_CHECK(http::handle_not_ported(get("/v1/delegation/runs")).has_value());
	LAPILLI_CHECK(http::handle_not_ported(get("/v1/sessions/s1/inject", "POST")).has_value());
	LAPILLI_CHECK(http::not_ported_reason("/v1/subsidiaries/sub-glab")->find("P9") != std::string_view::npos);
	//名前の先頭が同じだけの道・C++ 版が持つ口は載せない
	LAPILLI_CHECK(!http::not_ported_reason("/v1/costs").has_value());
	LAPILLI_CHECK(!http::not_ported_reason("/v1/control/cards").has_value());
	LAPILLI_CHECK(!http::not_ported_reason("/v1/staff").has_value());
	LAPILLI_CHECK(!http::not_ported_reason("/v1/inbox").has_value());
	LAPILLI_CHECK(!http::not_ported_reason("/v1/project-codes").has_value());
}
