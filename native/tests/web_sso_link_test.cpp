// Domain: web-access
// Cernere への自動接続 (spec/feature/cernere-link.md): ログインの控え、鍵の置き場所、つながる前と後の入口、つなぎ直し。
// 本物の Cernere との通しは tests/e2e/cernere_link.mjs
#include "http/access.hpp"
#include "http/login_door.hpp"
#include "web_sso/login_ticket.hpp"
#include "web_sso_channel_kit.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/url.hpp>

#include <filesystem>
#include <future>
#include <set>

using namespace concordia;
using namespace concordia::test::cernere_socket;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::int64_t kNow = 1800000000;
const std::string kHost = "cc.example.com";
const std::string kOwner = "aaaaaaaa-0000-4000-8000-000000000001";
const std::string kOther = "aaaaaaaa-0000-4000-8000-000000000002";
shared::SecretBox box(char fill = 'k') { return shared::SecretBox(std::string(32, fill)); }
HeaderReader cookies(const std::string& value) {
	return [value](std::string_view name) { return name == "cookie" ? std::optional(value) : std::nullopt; };
}
//Set-Cookie から、ブラウザが送り返す "名前=値"
std::string carried(const std::string& set_cookie) { return set_cookie.substr(0, set_cookie.find(';')); }
std::vector<std::string> set_cookies(const ServerResponse& response) {
	std::vector<std::string> out;
	for (const auto& [name, value] : response.headers) {
		if (name == "set-cookie") out.push_back(value);
	}
	return out;
}
std::string header_of(const ServerResponse& response, std::string_view name) { return lapilli::http::header_value(response.headers, name).value_or(""); }

//自動接続の口と operator.* だけに答える Cernere
struct Cernere {
	std::mutex mutex;
	std::set<std::string> codes;	//使える番号
	std::set<std::string> tokens;
	std::vector<std::string> bodies;	//redeem に来た本文
	std::string secret = "s-1";
	std::string who = kOwner;	//ログインする人
	int redeem_status = 200;
	bool identity_only = false;
	bool lets_in = true;	//鍵を渡した後のログインを通すか
	bool up = true, knows_link = true;
	FakeCernere socket{[this](Ws& ws, const std::string&) {
		answer_loop(ws, [this](const Json& message) -> std::optional<Json> {
			const std::lock_guard lock(mutex);
			const auto& asked = message.at("payload");
			const auto& action = message.at("action");
			Json session{{"userId", who}, {"projectKey", "concordia-abc"}, {"role", "admin"}, {"authTime", kNow}, {"expiresAt", kNow + 600}};
			if (identity_only) session["scope"] = "operator:identity";
			if (action == "login" && lets_in && codes.erase(asked.at("code").get<std::string>()) == 1) {
				const auto token = "cop_" + lapilli::crypto::random_hex(8);
				tokens.insert(token);
				return Json{{"type", "module_response"}, {"request_id", message.at("request_id")}, {"payload", {{"operatorToken", token}, {"session", session}}}};
			}
			if (action == "verify" && tokens.contains(asked.at("operatorToken").get<std::string>())) return Json{{"type", "module_response"}, {"request_id", message.at("request_id")}, {"payload", session}};
			return Json{{"type", "error"}, {"request_id", message.at("request_id")}, {"message", "no"}, {"error", {{"code", "unauthenticated"}, {"retryable", false}}}};
		});
	}};

	std::optional<lapilli::http::ClientResponse> fetch(const lapilli::http::ClientRequest& request) {
		const std::lock_guard lock(mutex);
		if (!up) return std::nullopt;
		lapilli::http::ClientResponse response;
		response.status = 200;
		if (request.url.ends_with("/about")) {
			response.status = knows_link ? 200 : 404;
			response.body = R"({"connectUrl":"https://id.example.com/connect"})";
		} else if (request.url.ends_with("/redeem")) {
			bodies.push_back(request.body);
			const auto body = Json::parse(request.body);
			response.status = codes.erase(body.at("code").get<std::string>()) == 1 ? redeem_status : 401;
			codes.insert("after-link");
			response.body = lapilli::json::stringify(Json{{"projectKey", "concordia-abc"}, {"clientId", "c-1"}, {"clientSecret", secret}, {"loginCode", "after-link"}});
		} else {
			response.status = Json::parse(request.body).at("client_secret") == secret ? 200 : 401;
			response.body = R"({"accessToken":"ptok","expiresIn":3600})";
		}
		return response;
	}
};

struct Bench {
	std::filesystem::path file = std::filesystem::temp_directory_path() / ("cc-link-" + lapilli::crypto::random_hex(8) + ".db");
	Cernere cernere;
	std::vector<std::string> log;
	std::unique_ptr<CernereLink> link;
	std::unique_ptr<http::LoginDoor> door;
	std::int64_t now = kNow;

	Bench() { restart(); }
	~Bench() {
		door.reset();
		link.reset();
		std::error_code ignored;
		for (const auto* tail : {"", "-wal", "-shm"}) std::filesystem::remove(file.string() + tail, ignored);
	}
	void restart(char key = 'k', const std::string& host = kHost, const std::string& owner = kOwner) {
		door.reset();
		link.reset();
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		options.wal = true;
		CernereLink::Options made;
		made.place = {cernere.socket.url(), host, owner};
		made.timeout = 2000ms;
		made.fetch = [this](const lapilli::http::ClientRequest& request) { return cernere.fetch(request); };
		made.now_ms = [this] { return now * 1000; };
		made.log = [this](const std::string& line) { log.push_back(line); };
		link = std::make_unique<CernereLink>(lapilli::sqlite::Database::open(file.string(), options), box(key), std::move(made));
		door = std::make_unique<http::LoginDoor>(*link, http::LoginDoor::Options{.now = [this] { return now; }, .log = [this](const std::string& line) { log.push_back(line); }});
	}
	static ServerRequest visit(const std::string& target, const std::string& cookie = {}) {
		ServerRequest request;
		request.method = "GET";
		request.target = target;
		request.path = target.substr(0, target.find('?'));
		request.query = target.contains('?') ? target.substr(target.find('?') + 1) : "";
		request.headers = {{"host", kHost}, {"cf-connecting-ip", "192.0.2.1"}, {"accept", "text/html"}};
		if (!cookie.empty()) request.headers.emplace_back("cookie", cookie);
		return request;
	}
	//ログインを始め、Cernere が番号を持たせて戻したところまで
	struct Started {
		std::string state, cookie, location;
	};
	Started start(const std::string& to = "/control") {
		const auto sent = door->handle(visit("/auth/cernere/login?to=" + lapilli::url::encode_uri_component(to)));
		LAPILLI_CHECK_EQ(sent.status, 303);
		const auto location = header_of(sent, "location");
		const auto parsed = lapilli::url::parse(location);
		LAPILLI_CHECK(parsed && parsed->origin() == "https://id.example.com" && parsed->pathname == "/connect");
		return {lapilli::url::query_get(lapilli::url::parse_query(parsed->search.substr(1)), "state").value_or(""), carried(set_cookies(sent).at(0)), location};
	}
	ServerResponse back(const Started& from, const std::string& code, bool first) {
		{
			const std::lock_guard lock(cernere.mutex);
			cernere.codes.insert(code);
		}
		return door->handle(visit(std::string("/auth/cernere/callback?") + (first ? "first=1&" : "") + "code=" + code + "&state=" + from.state, from.cookie));
	}
	//つなぎ、ログインした人の Cookie を返す
	std::string linked() {
		const auto done = back(start(), "first-code", true);
		LAPILLI_CHECK_EQ(done.status, 303);
		for (const auto& cookie : set_cookies(done)) {
			if (cookie.starts_with(kSsoCookie)) return carried(cookie);
		}
		throw std::runtime_error("no session cookie");
	}
};

} // namespace

LAPILLI_TEST("控え: 始めたブラウザだけが終えられる。期限切れ・別の state・別の鍵・読み替えは開かない (CC-LINK-INV-02)") {
	const auto ticket = new_ticket("/control?x=1", kNow);
	LAPILLI_CHECK(ticket.state.size() == 43 && ticket.verifier.size() == 43 && ticket.state != ticket.verifier);
	const auto set = ticket_cookie(ticket, box());
	LAPILLI_CHECK(set.starts_with("__Host-cc-login=") && set.ends_with("; Path=/; Max-Age=600; Secure; HttpOnly; SameSite=Lax"));
	LAPILLI_CHECK(!set.contains(ticket.state) && !set.contains(ticket.verifier));
	const auto read = [&](const std::string& cookie, const std::string& state, char key, std::int64_t now) { return read_ticket(cookies(cookie)("cookie"), state, box(key), now); };
	const auto back = read(carried(set), ticket.state, 'k', kNow + 599);
	LAPILLI_CHECK(back && back->verifier == ticket.verifier && back->to == "/control?x=1");
	LAPILLI_CHECK(!read(carried(set), ticket.state, 'k', kNow + 600));
	LAPILLI_CHECK(!read(carried(set), ticket.state + "x", 'k', kNow));
	LAPILLI_CHECK(!read(carried(set), "", 'k', kNow));
	LAPILLI_CHECK(!read(carried(set), ticket.state, 'z', kNow));
	LAPILLI_CHECK(!read("a=1", ticket.state, 'k', kNow));
	//同じ鍵で暗号化した別の値を、控えとして読まない
	LAPILLI_CHECK(!read("__Host-cc-login=" + lapilli::url::encode_uri_component(box().encrypt(R"({"state":"s","verifier":"v","to":"/","expires_at":9999999999})")), "s", 'k', kNow));
}

LAPILLI_TEST("戻り先: Cc の中だけ。ほかのサイトへ移る書き方とログイン自身は / にする") {
	for (const auto* good : {"/", "/control", "/a/b?c=d&e=%2F"}) LAPILLI_CHECK(is_local_place(good));
	for (const auto* bad : {"", "control", "//evil.example", "/\\evil.example", "https://evil.example", "/a\r\nset-cookie: x", "/a b", "/a#b", "/auth/cernere/login", "/\xe3\x81\x82"}) LAPILLI_CHECK(!is_local_place(bad));
	LAPILLI_CHECK_EQ(new_ticket("//evil.example", kNow).to, std::string("/"));
	LAPILLI_CHECK_EQ(login_location("/control?x=1"), std::string("/auth/cernere/login?to=%2Fcontrol%3Fx%3D1"));
	LAPILLI_CHECK_EQ(login_location("//evil.example"), std::string("/auth/cernere/login"));
}

LAPILLI_TEST("つながる前: 公開側は、ページを開いた人をログインへ送るだけ。ほかは本文の無い 401。手元は今のまま (CC-LINK-INV-01)") {
	Bench bench;
	int inside = 0;
	const auto handler = bench.door->wrap([&](ServerRequest&&, lapilli::http::Responder) { ++inside; });
	LAPILLI_CHECK(!bench.link->linked());
	const auto visit = http::send_to_login(Bench::visit("/control?x=1"), kHost, "no");
	LAPILLI_CHECK(visit.status == 303 && header_of(visit, "location") == "/auth/cernere/login?to=%2Fcontrol%3Fx%3D1" && header_of(visit, "cache-control") == "no-store");
	auto script = Bench::visit("/v1/health");
	script.headers.emplace_back("sec-fetch-mode", "cors");
	LAPILLI_CHECK_EQ(http::send_to_login(script, kHost, "no").status, 401);
	auto framed = Bench::visit("/");
	framed.headers.emplace_back("sec-fetch-mode", "navigate");
	framed.headers.emplace_back("sec-fetch-dest", "iframe");
	LAPILLI_CHECK_EQ(http::send_to_login(framed, kHost, "no").status, 401);
	auto posted = Bench::visit("/");
	posted.method = "POST";
	LAPILLI_CHECK_EQ(http::send_to_login(posted, kHost, "no").status, 401);
	//別の名前で来たトンネルの要求は、ログインへも送らない
	auto other = Bench::visit("/");
	other.headers[0].second = "other.example.com";
	LAPILLI_CHECK_EQ(http::send_to_login(other, kHost, "no").status, 401);
	//Cc の中の入口も、つながっていなければ通さない
	http::AccessOptions options;
	WebSsoConfig config;
	config.public_host = kHost;
	config.auto_link = true;
	options.sso = config;
	options.client = bench.link.get();
	const http::Access access(options);
	LAPILLI_CHECK_EQ(access.resolve(Bench::visit("/", "__Host-cc-sso=cop_x")).denied.value().status, 303);
	ServerRequest local;
	local.method = "GET";
	local.path = local.target = "/";
	local.headers = {{"host", "127.0.0.1:11111"}};
	LAPILLI_CHECK(!access.resolve(local).denied);
}

LAPILLI_TEST("最初のログイン: 鍵を直接受け取り、暗号化して置き、ログインまで済ませる。起動し直しても、つながったまま (CC-LINK-INV-03)") {
	Bench bench;
	std::vector<int> opened;
	bench.link->when_linked([&] { opened.push_back(1); });
	bench.link->when_linked([&] { opened.push_back(2); throw std::runtime_error("port in use"); });
	LAPILLI_CHECK(opened.empty());
	const auto started = bench.start();
	LAPILLI_CHECK(!started.location.contains("client_id") && started.location.contains("host=cc.example.com") && started.location.contains("code_challenge="));
	const auto done = bench.back(started, "first-code", true);
	LAPILLI_CHECK(done.status == 303 && header_of(done, "location") == "/control" && header_of(done, "referrer-policy") == "no-referrer");
	LAPILLI_CHECK_EQ(set_cookies(done).size(), std::size_t{3});
	LAPILLI_CHECK(opened == std::vector<int>({1, 2}));
	bench.link->when_linked([&] { opened.push_back(3); });
	LAPILLI_CHECK_EQ(opened.size(), std::size_t{3});
	LAPILLI_CHECK(bench.link->linked());
	//PKCE の元の値は、Cernere への通信にだけ出る
	const auto verifier = Json::parse(bench.cernere.bodies.at(0)).at("codeVerifier").get<std::string>();
	LAPILLI_CHECK(started.location.contains(lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw(verifier))) && !started.location.contains(verifier));
	for (const auto& line : bench.log) LAPILLI_CHECK(!line.contains("s-1") && !line.contains("first-code") && !line.contains(verifier));
	{
		auto db = lapilli::sqlite::Database::open(bench.file.string(), {});
		auto row = db.prepare("SELECT client_secret FROM cernere_link");
		LAPILLI_CHECK(row.step());
		LAPILLI_CHECK(row.column_text(0).starts_with("enc:v1:") && !row.column_text(0).contains("s-1"));
	}
	bench.restart();
	LAPILLI_CHECK(bench.link->linked());
	LAPILLI_CHECK(bench.start().location.contains("client_id=c-1"));
	//名前か鍵が違えば、前の資格情報は使わない
	bench.restart('z');
	LAPILLI_CHECK(!bench.link->linked());
	bench.restart('k', "other.example.com");
	LAPILLI_CHECK(!bench.link->linked());
}

LAPILLI_TEST("2 回目から: 同じ Cookie で入れ、Cernere が断れば次の要求からログインへ戻る。届かないだけなら 503 (CC-LINK-INV-04)") {
	Bench bench;
	const auto cookie = bench.linked();
	http::AccessOptions options;
	WebSsoConfig config;
	config.public_host = kHost;
	config.auto_link = true;
	options.sso = config;
	options.client = bench.link.get();
	const http::Access access(options);
	const auto inside = access.resolve(Bench::visit("/", cookie));
	LAPILLI_CHECK(!inside.denied && inside.context.public_side && inside.context.viewer.is_admin && inside.context.web_identity->user_id == kOwner);
	LAPILLI_CHECK_EQ(access.resolve(Bench::visit("/")).denied->status, 303);
	//Cloudflare の印が付いていても、それだけでは入れない
	auto asserted = Bench::visit("/v1/health");
	asserted.headers[2].second = "application/json";
	asserted.headers.emplace_back("cf-access-jwt-assertion", "jwt");
	LAPILLI_CHECK_EQ(access.resolve(asserted).denied->status, 401);
	const auto again = bench.back(bench.start(), "second-code", false);
	LAPILLI_CHECK_EQ(again.status, 303);
	LAPILLI_CHECK_EQ(bench.cernere.bodies.size(), std::size_t{1});
	{
		const std::lock_guard lock(bench.cernere.mutex);
		bench.cernere.tokens.clear();
	}
	const auto ended = access.resolve(Bench::visit("/", cookie));
	LAPILLI_CHECK(ended.denied->status == 303 && set_cookies(*ended.denied).at(0).starts_with("__Host-cc-sso=; "));
	bench.link->close();
	LAPILLI_CHECK_EQ(access.resolve(Bench::visit("/", cookie)).denied->status, 503);
}

LAPILLI_TEST("つなぎ直し: Cernere が鍵を断ったら、つながっていない状態に戻り、次のログインは client_id を付けない (CC-LINK-INV-05)") {
	Bench bench;
	const auto cookie = bench.linked();
	{
		const std::lock_guard lock(bench.cernere.mutex);
		bench.cernere.secret = "s-2";
	}
	bench.restart();	//資格を取り直す
	LAPILLI_CHECK(bench.link->linked());
	LAPILLI_CHECK_THROWS_AS(bench.link->verify(lapilli::url::decode_uri_component(cookie.substr(cookie.find('=') + 1)).value()), CernereRejected);
	LAPILLI_CHECK(!bench.link->linked());
	const auto started = bench.start();
	LAPILLI_CHECK(!started.location.contains("client_id"));
	LAPILLI_CHECK_EQ(bench.back(started, "again-code", true).status, 303);
	LAPILLI_CHECK(bench.link->linked());
}

LAPILLI_TEST("つないだ本人: 最初の人を覚え、別の管理者のつなぎ直しは断る。分からないままつながった状態は残さない (CC-LINK-INV-07)") {
	Bench bench;
	LAPILLI_CHECK(!bench.link->is_linker(kOwner) && !bench.link->is_linker(""));
	const auto set = [&](const auto& change) {
		const std::lock_guard lock(bench.cernere.mutex);
		change(bench.cernere);
	};
	//鍵は受け取れたのに、ログインが通らなかった
	bool opened = false;
	bench.link->when_linked([&] { opened = true; });
	set([](Cernere& cernere) { cernere.lets_in = false; });
	LAPILLI_CHECK(bench.back(bench.start(), "lost-code", true).status >= 400);
	LAPILLI_CHECK(!bench.link->linked() && !opened && !bench.link->is_linker(kOwner));
	bench.restart();
	LAPILLI_CHECK(!bench.link->linked());
	set([](Cernere& cernere) { cernere.lets_in = true; });
	bench.linked();
	LAPILLI_CHECK(bench.link->is_linker(kOwner) && !bench.link->is_linker(kOther) && !bench.link->is_linker(""));
	//別の管理者の、ただのログイン
	set([](Cernere& cernere) { cernere.who = kOther; });
	LAPILLI_CHECK_EQ(bench.back(bench.start(), "second-code", false).status, 303);
	LAPILLI_CHECK(bench.link->is_linker(kOwner) && !bench.link->is_linker(kOther));
	//鍵をなくしても、別の管理者ではつなぎ直せない
	bench.restart('z');
	LAPILLI_CHECK(!bench.link->linked() && !bench.link->is_linker(kOwner));
	LAPILLI_CHECK_EQ(bench.back(bench.start(), "wrong-user", true).status, 403);
	LAPILLI_CHECK(!bench.link->linked());
	set([](Cernere& cernere) { cernere.who = kOwner; });
	LAPILLI_CHECK_EQ(bench.back(bench.start(), "again-code", true).status, 303);
	LAPILLI_CHECK(bench.link->is_linker(kOwner) && !bench.link->is_linker(kOther));
	bench.restart('z');
	LAPILLI_CHECK(bench.link->is_linker(kOwner) && !bench.link->is_linker(kOther));
	//別の Cernere の利用者は、番号が同じでも別の人
	LinkStore store(lapilli::sqlite::Database::open(bench.file.string(), {}), box());
	LAPILLI_CHECK_THROWS_AS(store.save({"https://other.example.com", kHost, kOther}, {"p", "c", "s", kOther}, kNow), CernereRejected);
	LAPILLI_CHECK_THROWS_AS(store.save({bench.cernere.socket.url(), kHost, kOther}, {"p", "c", "s", kOther}, kNow), CernereRejected);
	LAPILLI_CHECK_THROWS_AS(store.save({bench.cernere.socket.url(), "other.example.com", kOwner}, {"p", "c", "s", kOwner}, kNow), CernereRejected);
	bench.restart('z', kHost, "");
	LAPILLI_CHECK(bench.link->is_linker(kOwner));
	bench.restart('z', kHost, kOther);
	LAPILLI_CHECK(!bench.link->linked());
	LAPILLI_CHECK_EQ(bench.back(bench.start(), "change", true).status, 403);
	bench.restart('z');
	LAPILLI_CHECK(bench.link->is_linker(kOwner));
}

LAPILLI_TEST("初回登録: 本人の指定なし・不正な指定では引き換えず、別人のログインも保存しない") {
	Bench bench;
	for (const auto* invalid : {"", "not-a-uuid", "00000000-0000-0000-0000-000000000000"}) {
		bench.restart('k', kHost, invalid);
		LAPILLI_CHECK_EQ(bench.back(bench.start(), "early", true).status, 403);
		LAPILLI_CHECK(bench.cernere.bodies.empty());
	}
	bench.restart();
	{
		const std::lock_guard lock(bench.cernere.mutex);
		bench.cernere.who = kOther;
	}
	LAPILLI_CHECK_EQ(bench.back(bench.start(), "someone-else", true).status, 403);
	bench.restart();
	LAPILLI_CHECK(!bench.link->linked());
}

LAPILLI_TEST("戻ってきた番号: 控えの無いブラウザ・やめた人・使い終わった番号では何も起きない。Cernere の不通と古い版は 503") {
	Bench bench;
	const auto started = bench.start();
	LAPILLI_CHECK_EQ(bench.back({started.state, "", ""}, "stolen", true).status, 400);
	LAPILLI_CHECK_EQ(bench.back({std::string(43, 'x'), started.cookie, ""}, "stolen", true).status, 400);
	LAPILLI_CHECK(bench.cernere.bodies.empty());
	const auto stopped = bench.door->handle(Bench::visit("/auth/cernere/callback?error=denied&state=" + started.state, started.cookie));
	LAPILLI_CHECK(stopped.status == 403 && set_cookies(stopped).at(0).starts_with("__Host-cc-login=; ") && bench.cernere.bodies.empty());
	LAPILLI_CHECK(header_of(stopped, "content-security-policy").contains("frame-ancestors 'none'"));
	LAPILLI_CHECK_EQ(bench.back(started, "good", true).status, 303);
	LAPILLI_CHECK_EQ(bench.door->handle(Bench::visit("/auth/cernere/callback?first=1&code=good&state=" + started.state, started.cookie)).status, 403);
	bench.now += 60;
	bench.cernere.redeem_status = 500;
	LAPILLI_CHECK_EQ(bench.back(bench.start(), "broken", true).status, 503);
	bench.restart();
	bench.cernere.knows_link = false;
	LAPILLI_CHECK_EQ(bench.door->handle(Bench::visit("/auth/cernere/login")).status, 503);
	bench.cernere.up = false;
	LAPILLI_CHECK_EQ(bench.door->handle(Bench::visit("/auth/cernere/login")).status, 503);
	auto post = Bench::visit("/auth/cernere/callback");
	post.method = "POST";
	LAPILLI_CHECK_EQ(bench.door->handle(post).status, 405);
}

LAPILLI_TEST("回数: 同じ相手は 1 分に 30 回まで。入った直後にまた戻されたら、回り続けずに止まる") {
	Bench bench;
	for (int i = 0; i < 30; ++i) LAPILLI_CHECK_EQ(bench.door->handle(Bench::visit("/auth/cernere/login")).status, 303);
	for (int i = 0; i < 400; ++i) LAPILLI_CHECK_EQ(bench.door->handle(Bench::visit("/auth/cernere/login")).status, 429);
	auto other = Bench::visit("/auth/cernere/login");
	other.headers[1].second = "192.0.2.2";
	LAPILLI_CHECK_EQ(bench.door->handle(other).status, 303);
	bench.now += 60;
	LAPILLI_CHECK_EQ(bench.door->handle(Bench::visit("/auth/cernere/login")).status, 303);
	const auto looping = bench.door->handle(Bench::visit("/auth/cernere/login?to=%2Fcontrol", carried(entered_cookie())));
	LAPILLI_CHECK(looping.status == 409 && looping.body.contains("/auth/cernere/login?to=%2Fcontrol&amp;again=1"));
	LAPILLI_CHECK_EQ(bench.door->handle(Bench::visit("/auth/cernere/login?to=%2Fcontrol&again=1", carried(entered_cookie()))).status, 303);
}

LAPILLI_TEST("an unknown relink outcome survives restart and prevents a second exchange") {
	Bench bench;
	bench.linked();
	bench.cernere.redeem_status = 500;
	LAPILLI_CHECK_EQ(bench.back(bench.start(), "lost", true).status, 503);
	const auto sent = bench.cernere.bodies.size();
	bench.restart();
	bench.cernere.redeem_status = 200;
	LAPILLI_CHECK_EQ(bench.back(bench.start(), "retry", true).status, 503);
	LAPILLI_CHECK_EQ(sent, bench.cernere.bodies.size());
	LAPILLI_CHECK(bench.link->is_linker(kOwner));
}

LAPILLI_TEST("operator identity alone does not authorize the legacy Cc admin screen") {
	Bench bench;
	bench.cernere.identity_only = true;
	LAPILLI_CHECK_EQ(bench.back(bench.start(), "scoped", true).status, 503);
	LAPILLI_CHECK(!bench.link->linked() && !bench.link->is_linker(kOwner));
}
