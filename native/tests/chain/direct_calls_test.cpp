// Domain: service-chain
// 一度だけ答える操作で、Actio・Genius・Memoria を呼ぶ所。C++ 版だけにある。
#include "actio/acting_for.hpp"
#include "actio/transport.hpp"
#include "chain/actio_link.hpp"
#include "chain/genius_link.hpp"
#include "chain/memoria_link.hpp"
#include "daily_goals/journal.hpp"
#include "fake_service.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>
#include <thread>

using namespace concordia;
using namespace concordia::chain;
using lapilli::Json;

namespace {

constexpr celeritas::ContractErrors kActioErrors{.version_unsupported = 0x0b01, .unauthenticated = 0x0b02, .busy = 0x0b08, .unavailable = 0x0b09};
constexpr celeritas::ContractErrors kGeniusErrors{.version_unsupported = 0x0701, .unauthenticated = 0x0702, .busy = 0x0705, .unavailable = 0x0706};
constexpr celeritas::ContractErrors kMemoriaErrors{.version_unsupported = 0x0e01, .unauthenticated = 0x0e02, .busy = 0x0e05, .unavailable = 0x0e06};
const std::vector<std::uint16_t> kActioOperations{0x0b01, 0x0b02, 0x0b03, 0x0b10, 0x0b11, 0x0b12, 0x0b13, 0x0b18};
constexpr int kFits = 100;	//偽の Actio の 1 回の答えに入る件数

std::unexpected<celeritas::Refusal> refused(std::uint16_t code, bool retryable = false) {
	return std::unexpected(celeritas::Refusal{.code = code, .retryable = retryable, .message = "private reason", .diagnostics = {}});
}

//Cernere と、呼ぶ相手 1 つと、Concordia の通信
struct World {
	test::FakeCernere cernere;
	std::string key = test::new_key();
	test::FakeService service;
	std::shared_ptr<ServiceLink> link;

	World(const char* name, celeritas::ContractErrors errors) : service(cernere, name, errors) { cernere.enroll(kSelfService, key); }
	void open(const std::vector<std::uint16_t>& operations) {
		service.open(operations);
		cernere.open();
		LinkConfig config;
		config.private_key_pem = key;
		config.client_id = "id";
		config.client_secret = "secret";
		config.cernere_keys = {test::fingerprint(cernere.own_key)};
		config.cernere.local_name = cernere.local_name;
		link = std::move(*ServiceLink::start(config, {}));
		for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60); link->service_auth(service_name()).empty();) {
			LAPILLI_CHECK(std::chrono::steady_clock::now() < until);
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}
	[[nodiscard]] SingleCaller caller(SinglePeer peer) const { return {link, peer, PeerPlace{.url = {}, .local_name = service.local_name}}; }
	[[nodiscard]] virtual const char* service_name() const = 0;
	virtual ~World() = default;
	World(const World&) = delete;
	World& operator=(const World&) = delete;
};

struct ActioWorld : World {
	int http = 0;	//HTTP の口を探しに来た数
	std::vector<std::string> warnings;
	std::unique_ptr<actio::Transport> transport;
	std::function<test::FakeService::Answered(const test::FakeService::Asked&)> tasks = [](const auto&) { return Json{{"task", {{"id", "t1"}}}}; };

	ActioWorld() : World(kActioService, kActioErrors) {
		service.answer = [this](const test::FakeService::Asked& asked) -> test::FakeService::Answered {
			if (asked.operation == 0x0b01) return Json{{"id", "actio-local"}, {"localMode", true}, {"access", "loopback"}};
			if (asked.operation == 0x0b02) return Json{{"teams", {{{"id", "team-1"}, {"role", "leader"}}}}};
			return tasks(asked);
		};
	}
	void start() {
		open(kActioOperations);
		actio::TransportOptions options;
		options.find = [this](std::int64_t) -> std::optional<excubitor::Service> {
			++http;
			return std::nullopt;
		};
		options.token = [](const std::string&) { return std::optional<std::string>("token"); };
		options.warn = [this](const std::string& message) { warnings.push_back(message); };
		options.sleep = [](std::int64_t) {};
		transport = std::make_unique<actio::Transport>(std::move(options));
		transport->use_link(std::make_shared<ActioLink>(caller(kActioPeer)));
	}
	[[nodiscard]] const char* service_name() const override { return kActioService; }
	std::string failure(const char* method, const char* path, const std::optional<Json>& body = std::nullopt) {
		try {
			transport->request(actio::local_access(), method, path, body);
		} catch (const actio::ActioError& error) {
			return error.what();
		}
		return "";
	}
};

struct GeniusWorld : World {
	GeniusWorld() : World(kGeniusService, kGeniusErrors) {}
	[[nodiscard]] const char* service_name() const override { return kGeniusService; }
	[[nodiscard]] ana::AdviceResult ask() const {
		ana::GeniusDeps deps;
		deps.now_ms = [] { return std::int64_t{1000}; };
		deps.search = card_search(caller(kGeniusPeer));
		return ana::GeniusAdvisor(std::move(deps)).ask({ana::AdviceCategory::parttimer, "公開を許可", "対象の版が決まった"});
	}
};

struct MemoriaWorld : World {
	int http = 0;	//HTTP の口へ出た数
	std::string base = "http://127.0.0.1:5180";
	HttpFetch fetch;

	MemoriaWorld() : World(kMemoriaService, kMemoriaErrors) {}
	void start() {
		open({0x0e01, 0x0e02, 0x0e03, 0x0e04});
		fetch = memoria_fetch(caller(kMemoriaPeer), base, [this](const lapilli::http::ClientRequest&) {
			++http;
			return lapilli::http::ClientResponse{};
		});
	}
	[[nodiscard]] const char* service_name() const override { return kMemoriaService; }
	[[nodiscard]] int put_article(const Json& body, const std::string& to = "http://127.0.0.1:5180") const {
		lapilli::http::ClientRequest request;
		request.method = "PUT";
		request.url = to + "/api/ai/articles/imports/kf-1";
		request.body = body.dump();
		return fetch(request).status;
	}
};

} // namespace

LAPILLI_TEST("Actio の HTTP の口は、対になる操作に読み替える") {
	const auto is = [](const std::optional<ActioCall>& call, std::uint16_t operation, const Json& params) { return call && call->operation == operation && call->params == params; };
	const Json body{{"title", "x"}};
	LAPILLI_CHECK(is(actio_call("GET", "/api/projects/cc", {}), 0x0b03, Json::object()));
	LAPILLI_CHECK(is(actio_call("GET", "/api/tasks/categories", {}), 0x0b18, Json::object()));
	const auto list = actio_call("GET", "/api/tasks?scope=all&status=open%2Cdoing&limit=500", {});
	LAPILLI_CHECK(is(list, 0x0b10, Json{{"scope", "all"}, {"status", "open,doing"}, {"limit", "500"}}) && list->page == 500);
	LAPILLI_CHECK(is(actio_call("GET", "/api/tasks/a%2Fb", {}), 0x0b11, Json{{"id", "a/b"}}));
	LAPILLI_CHECK(is(actio_call("POST", "/api/tasks", body), 0x0b12, Json{{"task", body}}));
	LAPILLI_CHECK(is(actio_call("PATCH", "/api/tasks/t1", body), 0x0b13, Json{{"id", "t1"}, {"changes", body}}));
	//対になる操作の無い物は、HTTP の口に残す
	for (const char* path : {"/api/tasks/", "/api/tasks/t1/comments", "/api/tasks/t1?view=full", "/api/tasks?q=a&q=b", "/api/tasksets", "/api/teams?x=1", "/api/other"}) {
		LAPILLI_CHECK(!actio_call("GET", path, {}));
	}
	LAPILLI_CHECK(!actio_call("DELETE", "/api/tasks/t1", {}) && !actio_call("POST", "/api/tasks", {}));
}

LAPILLI_TEST("ローカルの持ち主の読み書きは通信で頼み、毎回持ち主を確かめる") {
	ActioWorld world;
	world.start();
	const auto made = world.transport->request(actio::local_access(), "POST", "/api/tasks", Json{{"title", "x"}, {"teamId", nullptr}});
	LAPILLI_CHECK_EQ(made["task"]["id"], Json("t1"));
	auto asked = world.service.asked();
	LAPILLI_CHECK_EQ(asked.size(), std::size_t{2});
	LAPILLI_CHECK(asked[0].operation == 0x0b01 && asked[1].operation == 0x0b12);
	LAPILLI_CHECK(asked[1].params == Json({{"task", {{"title", "x"}, {"teamId", nullptr}}}}));
	//チームの範囲なら、チームの leader かも確かめる
	auto access = actio::local_access();
	access.team_id = "team-1";
	LAPILLI_CHECK(world.transport->request(access, "GET", "/api/tasks/t1").contains("task"));
	access.team_id = "team-2";
	try {
		world.transport->request(access, "GET", "/api/tasks/t1");
		LAPILLI_CHECK(false);
	} catch (const actio::ActioError& error) {
		LAPILLI_CHECK_EQ(std::string(error.what()), std::string("Actio task team access mismatch"));
	}
	LAPILLI_CHECK_EQ(world.http, 0);
}

LAPILLI_TEST("通信で伝えられない要求は、今の HTTP の口で頼む") {
	ActioWorld world;
	world.start();
	const auto by_http = [&](const actio::Binding& access, const char* method, const char* path, const Json& body) {
		const int before = world.http;
		try {
			world.transport->request(access, method, path, body);
		} catch (const actio::ActioError& error) {
			LAPILLI_CHECK_EQ(std::string(error.what()), std::string(actio::kServiceUnavailable));	//この試験に HTTP の Actio は居ない
		}
		return world.http == before + 1;
	};
	//トークンで名乗る要求
	actio::Binding bearer;
	bearer.owner_id = "owner-1";
	bearer.token_env = "ACTIO_TOKEN";
	LAPILLI_CHECK(by_http(bearer, "GET", "/api/tasks/t1", nullptr));
	LAPILLI_CHECK(world.service.asked().empty());
	{
		//だれの指示かを付ける書き込み
		const actio::ActingForScope scope(actio::Requester{"discord", "123456789012345678"});
		LAPILLI_CHECK(by_http(actio::local_access(), "PATCH", "/api/tasks/t1", Json{{"status", "open"}}));
		LAPILLI_CHECK(world.service.asked().empty());
		LAPILLI_CHECK(world.transport->request(actio::local_access(), "GET", "/api/tasks/t1").contains("task"));
	}
	//CBOR の決まりで運べない数
	LAPILLI_CHECK(by_http(actio::local_access(), "POST", "/api/tasks", Json{{"title", "x"}, {"weight", 0.5}}));
	LAPILLI_CHECK_EQ(world.service.count(0x0b12), std::int64_t{0});
}

LAPILLI_TEST("大きすぎる一覧は、件数を減らして同じ所から読む") {
	ActioWorld world;
	world.tasks = [](const test::FakeService::Asked& asked) -> test::FakeService::Answered {
		if (std::stoi(asked.params["limit"].get<std::string>()) > kFits) return refused(0x0b07);
		return Json{{"tasks", Json::array()}, {"nextCursor", nullptr}};
	};
	world.start();
	LAPILLI_CHECK(world.transport->request(actio::local_access(), "GET", "/api/tasks?scope=owned&limit=500&cursor=c1").contains("tasks"));
	std::vector<std::string> limits;
	for (const auto& asked : world.service.asked()) {
		if (asked.operation != 0x0b10) continue;
		limits.push_back(asked.params["limit"].get<std::string>());
		LAPILLI_CHECK_EQ(asked.params["cursor"], Json("c1"));
	}
	LAPILLI_CHECK(limits == std::vector<std::string>({"500", "125", "31"}));
}

LAPILLI_TEST("Actio の断りは HTTP の口と同じ失敗にし、読み取りだけを一度やり直す") {
	ActioWorld world;
	test::FakeService::Answered next = refused(0x0b05);
	world.tasks = [&next](const auto&) { return next; };
	world.start();
	LAPILLI_CHECK_EQ(world.failure("GET", "/api/tasks/t1"), actio::rejected_message(404));
	LAPILLI_CHECK_EQ(world.service.count(0x0b11), std::int64_t{1});
	next = refused(0x0b04);
	LAPILLI_CHECK_EQ(world.failure("PATCH", "/api/tasks/t1", Json{{"status", "open"}}), actio::rejected_message(403));
	//混んでいる
	next = refused(0x0b08, true);
	LAPILLI_CHECK_EQ(world.failure("GET", "/api/tasks/t2"), actio::rejected_message(503));
	LAPILLI_CHECK_EQ(world.service.count(0x0b11), std::int64_t{3});
	LAPILLI_CHECK_EQ(world.failure("POST", "/api/tasks", Json{{"title", "x"}}), actio::rejected_message(503));
	LAPILLI_CHECK_EQ(world.service.count(0x0b12), std::int64_t{1});
	//書いた後に、答えだけが大きすぎた
	next = refused(0x0b07);
	LAPILLI_CHECK_EQ(world.failure("POST", "/api/tasks", Json{{"title", "x"}}), std::string(actio::kOutcomeUnknown));
	//相手の文は、どこにも出さない
	for (const auto& line : world.warnings) LAPILLI_CHECK(line.find("private") == std::string::npos && line.starts_with("Actio link request failed"));
}

LAPILLI_TEST("サービスとしての紐付けは、公開モードで断られる持ち主とチームの問いを出さず、チームの一覧だけを頼む") {
	ActioWorld world;
	auto usual = world.service.answer;
	world.service.answer = [usual](const test::FakeService::Asked& asked) -> test::FakeService::Answered {
		//公開モードの Actio がサービスに許すのは、タスクの読み取りだけ
		if (asked.operation != 0x0b10 && asked.operation != 0x0b11) return refused(0x0b04);
		return usual(asked);
	};
	test::FakeService::Answered next = Json{{"tasks", Json::array()}, {"nextCursor", nullptr}};
	world.tasks = [&next](const auto&) { return next; };
	world.start();
	actio::Binding binding;
	binding.owner_id = actio::kServiceOwner;
	binding.auth_mode = "service";
	binding.team_id = "team-1";
	LAPILLI_CHECK(world.transport->request(binding, "GET", "/api/tasks?scope=all&team_id=team-1").contains("tasks"));
	LAPILLI_CHECK_EQ(world.service.asked().size(), std::size_t{1});
	LAPILLI_CHECK_EQ(world.service.asked().front().params, (Json{{"scope", "all"}, {"team_id", "team-1"}}));
	//チームに足されていないなどの断りは、そのまま失敗にする
	next = refused(0x0b04);
	std::string failure;
	try {
		world.transport->request(binding, "GET", "/api/tasks/t1");
	} catch (const actio::ActioError& error) {
		failure = error.what();
	}
	LAPILLI_CHECK_EQ(failure, actio::rejected_message(403));
	LAPILLI_CHECK_EQ(world.http, 0);
}

LAPILLI_TEST("資格を断られたら一度だけ取り直し、相手が居なければ HTTP へ逃げずに失敗にする") {
	ActioWorld world;
	world.start();
	world.service.refuse_auth_once();
	LAPILLI_CHECK(world.transport->request(actio::local_access(), "GET", "/api/tasks/t1").contains("task"));
	world.service.close();
	LAPILLI_CHECK_EQ(world.failure("GET", "/api/tasks/t1"), std::string("Actio read connection failed"));
	world.link->stop();
	LAPILLI_CHECK_EQ(world.failure("GET", "/api/tasks/t1"), std::string("Actio read connection failed"));
	LAPILLI_CHECK_EQ(world.http, 0);
}

LAPILLI_TEST("Genius の検索は、HTTP の口と同じ本文で頼み、点を小数に戻して読む") {
	GeniusWorld world;
	const auto card = [](const char* id, int points, const char* judgment) {
		return Json{{"id", id}, {"scorePpm", points}, {"situation", "状況"}, {"judgment", judgment}, {"domain", "workflow"}, {"tags", Json::array()}};
	};
	test::FakeService::Answered next = Json{{"cards", {card("c-1", 700000, "後で"), card("c-2", 900000, "先に試験を通す"), card("c-3", 200000, "遠い")}}, {"tookMs", 3}};
	world.service.answer = [&next](const auto&) { return next; };
	world.open({0x0701});
	const auto advice = world.ask();
	LAPILLI_CHECK(advice.has_value());
	LAPILLI_CHECK_EQ(advice->summary, std::string("先に試験を通す"));
	LAPILLI_CHECK(advice->basis_refs == std::vector<std::string>({"c-2", "c-1"}));
	LAPILLI_CHECK(world.service.asked().front().params == Json({{"k", 8}, {"text", "[パートタイマー] 公開を許可\n理由: 対象の版が決まった"}, {"categories", {"workflow", "delegation"}}}));	//CBOR は短い名前から並べる
	//断りも切断も「意見なし」。相手の文は載せない
	for (const auto code : {0x0703, 0x0704, 0x0705, 0x0707}) {
		next = refused(static_cast<std::uint16_t>(code), true);
		const auto none = world.ask();
		LAPILLI_CHECK(!none && none.error().reason == ana::NoAdviceReason::unavailable && none.error().detail.find("private") == std::string::npos);
	}
	next = Json{{"cards", "x"}};
	LAPILLI_CHECK(world.ask().error().reason == ana::NoAdviceReason::unreadable);
	world.service.close();
	LAPILLI_CHECK(world.ask().error().reason == ana::NoAdviceReason::unavailable);
}

LAPILLI_TEST("Memoria の HTTP の口は、対になる操作に読み替える") {
	const auto is = [](const std::optional<MemoriaCall>& call, std::uint16_t operation, const Json& params) { return call && call->operation == operation && call->params == params; };
	const Json text{{"title", "題"}, {"markdown", "本文"}};
	LAPILLI_CHECK(is(memoria_call("GET", "/api/diary/2026-12-26/sections/concordia-daily-goal", ""), 0x0e01, Json{{"date", "2026-12-26"}, {"source", "concordia-daily-goal"}}));
	LAPILLI_CHECK(is(memoria_call("PUT", "/api/diary/2026-12-26/sections/a%20b", text.dump()), 0x0e02, Json{{"title", "題"}, {"markdown", "本文"}, {"date", "2026-12-26"}, {"source", "a b"}}));
	LAPILLI_CHECK(is(memoria_call("POST", "/api/notes/from-text", text.dump()), 0x0e03, text));
	LAPILLI_CHECK(is(memoria_call("PUT", "/api/ai/articles/imports/kf%2F1", Json{{"title", "題"}}.dump()), 0x0e04, Json{{"title", "題"}, {"key", "kf/1"}}));
	//対になる操作の無い物は、HTTP の口に残す
	for (const char* path : {"/api/diary/2026-12-26", "/api/diary/2026-12-26/sections/", "/api/diary//sections/x", "/api/diary/2026-12-26/sections/x/y", "/api/diary/2026-12-26/sections/x?a=1", "/api/notes", "/api/ai/articles/imports/k"}) {
		LAPILLI_CHECK(!memoria_call("GET", path, ""));
	}
	LAPILLI_CHECK(!memoria_call("DELETE", "/api/diary/2026-12-26/sections/x", "{}") && !memoria_call("PUT", "/api/ai/articles/imports/", "{}"));
	LAPILLI_CHECK(!memoria_call("PUT", "/api/ai/articles/imports/k", Json{{"title", nullptr}}.dump()) && !memoria_call("POST", "/api/notes/from-text", "x"));
	LAPILLI_CHECK(!memoria_call("PUT", "/api/ai/articles/imports/k", Json{{"key", "other"}}.dump()));
}

LAPILLI_TEST("日のまとめは Memoria に通信で書き、断りと「分からない」を HTTP の口と同じに分ける") {
	using Kind = daily_goals::JournalResult::Kind;
	MemoriaWorld world;
	test::FakeService::Answered next = Json{{"note", {{"id", "n-1"}}}, {"url", "/tabula/#page=n-1"}, {"external_id", "x"}, {"created", true}};
	world.service.answer = [&next](const auto&) { return next; };
	world.start();
	const auto journal = daily_goals::memoria_journal(world.base + "/", world.fetch);
	const auto note = journal.create_note("2026-12-26", "題", "本文");
	LAPILLI_CHECK(note.kind == Kind::ok && note.note_id == "n-1" && note.url == "http://127.0.0.1:5180/tabula/#page=n-1");
	const auto asked = world.service.asked().back();
	LAPILLI_CHECK(asked.operation == 0x0e03 && asked.params.size() == 4 && asked.params["external_id"] == Json("concordia-daily-goal:2026-12-26") && asked.params["markdown"] == Json("本文"));
	LAPILLI_CHECK(journal.put_diary("2026-12-26", "題", "本文").kind == Kind::ok);
	LAPILLI_CHECK_EQ(world.service.asked().back().params["date"], Json("2026-12-26"));
	LAPILLI_CHECK(journal.check_diary("2026-12-26").exists);
	next = refused(0x0e07);
	const auto none = journal.check_diary("2026-12-26");
	LAPILLI_CHECK(none.kind == Kind::ok && !none.exists);
	for (const auto code : {0x0e01, 0x0e03, 0x0e04}) {
		next = refused(static_cast<std::uint16_t>(code));
		LAPILLI_CHECK(journal.put_diary("2026-12-26", "題", "本文").kind == Kind::rejected);
	}
	for (const auto code : {0x0e05, 0x0e06, 0x0e08}) {
		next = refused(static_cast<std::uint16_t>(code), true);
		LAPILLI_CHECK(journal.create_note("2026-12-26", "題", "本文").kind == Kind::unknown);
	}
	//資格は一度だけ取り直す
	next = Json{{"date", "2026-12-26"}};
	world.service.refuse_auth_once();
	LAPILLI_CHECK(journal.put_diary("2026-12-26", "題", "本文").kind == Kind::ok);
	//相手が居なければ、HTTP へ逃げずに「分からない」
	world.service.close();
	LAPILLI_CHECK(journal.put_diary("2026-12-26", "題", "本文").kind == Kind::unknown);
	LAPILLI_CHECK_EQ(world.http, 0);
}

LAPILLI_TEST("Memoria への大きすぎる記事と、ほかの宛先は、HTTP の口で送る") {
	MemoriaWorld world;
	world.service.answer = [](const auto&) { return Json{{"id", 7}, {"created", true}}; };
	world.start();
	const auto article = [](std::size_t size) { return Json{{"title", "題"}, {"body_md", std::string(size, 'x')}, {"source_url", "https://example.test/a"}}; };
	LAPILLI_CHECK_EQ(world.put_article(article(kLargestMemoriaRequest - 1024)), 200);
	LAPILLI_CHECK_EQ(world.put_article(article(100), "HTTP://127.0.0.1:5180"), 200);
	LAPILLI_CHECK_EQ(world.http, 0);
	(void)world.put_article(article(kLargestMemoriaRequest));
	(void)world.put_article(article(100), "http://127.0.0.1:51800");
	LAPILLI_CHECK_EQ(world.http, 2);
	LAPILLI_CHECK_EQ(world.service.count(0x0e04), std::int64_t{2});
}
