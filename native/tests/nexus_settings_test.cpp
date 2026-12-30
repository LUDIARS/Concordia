// Domain: nexus-intake
// 各自の Nexus の設定を Cc で認める (計画の決定 90、spec/feature/nexus-cc-settings.md)。
//   送る形の検査・締めると緩めるの分け方・だれが認められるか・見ていた物と認めた物が食い違わないこと・取り消しと登録し直しを、口から通して確かめる。
#include "app/auto_loop_runtime.hpp"
#include "app/nexus_settings_runtime.hpp"
#include "control_cards/schema.hpp"
#include "http/nexus_settings_routes.hpp"
#include "nexus_inbound_support.hpp"

#include <lapilli/test/check.hpp>

#include <memory>
#include <stdexcept>

using namespace concordia;
using namespace concordia::test;

namespace {

constexpr std::int64_t kStart = 1798167600000;	//2026-12-25 12:00 (日本時間)
constexpr const char* kPath = "/v1/nexus/settings";

Json grant(const char* key, const Json& value) { return Json{{"key", key}, {"value", value}}; }
Json on(const char* key) { return grant(key, true); }
Json project(const char* code) { return grant("auto_loop.projects", code); }
Json model(const char* id, int order = 0) { return grant("models.candidates", Json{{"provider", "claude"}, {"modelId", id}, {"sortOrder", order}}); }
Json offer(const std::string& sha = std::string(64, 'a')) {
	return grant("approved_offers", Json{{"site", "hq"}, {"kind", "skill"}, {"name", "review"}, {"version", 3}, {"sha256", sha}});
}
Json body_of(std::initializer_list<Json> grants) {
	Json list = Json::array();
	for (const auto& one : grants) list.push_back(one);
	return Json{{"schemaVersion", 1}, {"grants", list}};
}

http::RequestContext signed_in(const std::string& user, bool admin = false) {
	http::RequestContext context;
	context.public_side = true;
	context.viewer.user_id = user;
	context.viewer.is_admin = admin;
	context.web_identity = web_sso::EnterpriseSession{user, "concordia", "org", admin ? "admin" : "member", 0};
	return context;
}

struct World {
	InboundSites net{kStart};
	std::unique_ptr<control_cards::ControlCardRepository> cards;
	nexus::SettingsStore store{net.files.open()};
	std::unique_ptr<nexus::SettingsApproval> approval;
	http::NexusSettingsRouteDeps deps;
	int serial = 0;

	World() {
		auto db = net.files.open();
		control_cards::ensure_schema(db);
		cards = std::make_unique<control_cards::ControlCardRepository>(std::move(db));
		restart();
	}
	void restart() {
		approval = std::make_unique<nexus::SettingsApproval>(store, nexus::SettingsApprovalDeps{cards.get(), net.owners, [] { return std::vector<nexus::MachineSite>{{"site-a", "開発PC", std::nullopt, false}}; },
																  [this] { return net.now; }, [this] { return "card-" + std::to_string(++serial); }});
		deps = {&net.sites, approval.get(), true, net.owners};
	}
	Answer send(const Json& body, const std::string& site = "site-a") { return answer_of(http::handle_nexus_settings(deps, net.signed_request(site, "POST", kPath, body.dump()), {})); }
	Json view(const http::RequestContext& who) { return answer_of(http::handle_nexus_settings(deps, InboundSites::request("GET", kPath), who)).body.at("sites"); }
	Json own_view() { return view(signed_in("user-a")).at(0); }
	Answer act(const std::string& action, const std::string& id, const http::RequestContext& who, const std::string& site = "site-a", bool same_origin = true) {
		auto request = InboundSites::request("POST", std::string(kPath) + "/" + site + "/" + action, Json{{"requestId", id}}.dump());
		request.headers.emplace_back("content-type", "application/json");
		request.headers.emplace_back("host", "cc.example");
		if (same_origin) {
			request.headers.emplace_back("origin", "https://cc.example");
			request.headers.emplace_back("sec-fetch-site", "same-origin");
		}
		return answer_of(http::handle_nexus_settings(deps, request, who));
	}
	//いま待っている物を持ち主が認める
	void approve() { LAPILLI_CHECK_EQ(act("approve", own_view().at("request").at("requestId").get<std::string>(), signed_in("user-a")).status, 200); }
	std::vector<control_cards::ControlCard> open_cards() { return cards->list_open_by_kind_prefix("nexus-settings:"); }
};

std::set<std::string> keys(const Json& approved) {
	std::set<std::string> out;
	for (const auto& one : approved) out.insert(one.at("key").get<std::string>() + "=" + (one.at("value").is_string() ? one.at("value").get<std::string>() : one.at("value").dump()));
	return out;
}
using Keys = std::set<std::string>;
bool holds(const Json& lines, const std::string& text) {
	return std::any_of(lines.begin(), lines.end(), [&](const Json& line) { return line.get<std::string>().find(text) != std::string::npos; });
}

} // namespace

LAPILLI_TEST("名乗らない要求・旗が切・形の違う一覧は受けない") {
	World w;
	LAPILLI_CHECK_EQ(answer_of(http::handle_nexus_settings(w.deps, InboundSites::request("POST", kPath, body_of({}).dump()), {})).status, 401);
	const auto refused = [&](const Json& body, const std::string& where) {
		const auto got = w.send(body);
		LAPILLI_CHECK_EQ(got.status, 400);
		LAPILLI_CHECK(got.detail().starts_with(where));
	};
	refused(Json{{"schemaVersion", 1}}, "body.grants: required");
	refused(Json{{"schemaVersion", 1}, {"grants", Json::array()}, {"sha256", "x"}}, "body.sha256: unknown key");
	refused(body_of({on("gate.enabled")}), "body.grants[0].key: unexpected value");
	refused(body_of({grant("auto_loop.enabled", false)}), "body.grants[0].value: must be true");
	refused(body_of({grant("auto_loop.enabled", "true")}), "body.grants[0].value: expected boolean");
	refused(body_of({grant("auto_loop.limit", 1)}), "body.grants[0].value: expected integer 2..32");
	refused(body_of({grant("auto_loop.limit", 33)}), "body.grants[0].value");
	refused(body_of({grant("auto_loop.limit", 2), grant("auto_loop.limit", 3)}), "body.grants[1]: duplicated");
	refused(body_of({project("Cc"), project("Cc")}), "body.grants[1]: duplicated");
	refused(body_of({grant("owner_id", "a"), grant("owner_id", "b")}), "body.grants[1]: duplicated");
	refused(body_of({model("m-1", 0), model("m-1", 1)}), "body.grants[1]: duplicated");
	refused(body_of({grant("models.candidates", Json{{"provider", "claude"}, {"modelId", "m"}, {"sortOrder", 0}, {"active", true}})}), "body.grants[0].value.active: unknown key");
	refused(body_of({offer("ABC")}), "body.grants[0].value.sha256");
	refused(body_of({project("Cc\nEx")}), "body.grants[0].value: must be one line");
	refused(Json{{"schemaVersion", 1}, {"grants", Json::array({Json{{"key", "owner_id"}}})}}, "body.grants[0].value: required");
	Json many = body_of({});
	for (int i = 0; i < 501; ++i) many["grants"].push_back(project(("p" + std::to_string(i)).c_str()));
	refused(many, "body.grants: at most 500 items");
	refused(Json{{"schemaVersion", 1}, {"grants", Json::array({project(std::string(70 * 1024, 'a').c_str())})}}, "body: too large");
	LAPILLI_CHECK(w.store.list().empty());
	//負の並び順は、Nexus の設定ファイルで書ける
	LAPILLI_CHECK_EQ(w.send(body_of({model("m-1", -5)})).status, 200);
	w.deps.enabled = false;
	LAPILLI_CHECK_EQ(w.send(body_of({})).error(), std::string("nexus_settings_disabled"));
	LAPILLI_CHECK_EQ(w.act("approve", "x", signed_in("user-a")).status, 503);
	w.deps = {&w.net.sites, nullptr, true, w.net.owners};
	LAPILLI_CHECK_EQ(w.send(body_of({})).error(), std::string("nexus_settings_unavailable"));
}

LAPILLI_TEST("緩める変更は持ち主が認めるまで効かず、カードは 1 枚だけ出る") {
	World w;
	const auto body = body_of({grant("owner_id", "user-1"), on("auto_loop.enabled"), project("Cc"), grant("auto_loop.limit", 3)});
	auto got = w.send(body);
	LAPILLI_CHECK_EQ(got.status, 200);
	LAPILLI_CHECK_EQ(got.body.at("revision").get<int>(), 0);
	LAPILLI_CHECK(got.body.at("approved").empty());
	LAPILLI_CHECK_EQ(got.body.at("request").at("state").get<std::string>(), std::string("waiting"));
	LAPILLI_CHECK_EQ(got.body.at("request").at("since").get<std::string>(), std::string("2026-12-25T03:00:00.000Z"));
	const auto id = got.body.at("request").at("requestId").get<std::string>();
	LAPILLI_CHECK_EQ(id.size(), std::size_t{64});
	LAPILLI_CHECK(!w.approval->loop_approved("site-a"));
	//順番を替えて送り直しても、同じ変更で、カードも増えない
	w.net.now += 60'000;
	got = w.send(body_of({project("Cc"), grant("auto_loop.limit", 3), on("auto_loop.enabled"), grant("owner_id", "user-1")}));
	LAPILLI_CHECK_EQ(got.body.at("request").at("requestId").get<std::string>(), id);
	LAPILLI_CHECK_EQ(got.body.at("request").at("since").get<std::string>(), std::string("2026-12-25T03:00:00.000Z"));
	auto cards = w.open_cards();
	LAPILLI_CHECK_EQ(cards.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(cards[0].source_kind, std::string("nexus-settings:site-a"));
	LAPILLI_CHECK_EQ(cards[0].source_key, id);
	LAPILLI_CHECK(cards[0].owner_user_id == std::optional<std::string>("user-a"));
	LAPILLI_CHECK(cards[0].summary.find("開発PC") != std::string::npos && cards[0].summary.find("4 件") != std::string::npos);
	const auto view = w.own_view();
	LAPILLI_CHECK(view.at("canDecide").get<bool>());
	const auto& added = view.at("request").at("added");
	LAPILLI_CHECK_EQ(added.size(), std::size_t{4});
	LAPILLI_CHECK(holds(added, "「user-1」") && holds(added, "オートループを動かす") && holds(added, "プロジェクト「Cc」") && holds(added, "3 件まで"));
	w.approve();
	got = w.send(body);
	LAPILLI_CHECK_EQ(got.body.at("revision").get<int>(), 1);
	LAPILLI_CHECK(keys(got.body.at("approved")) == Keys({"owner_id=user-1", "auto_loop.enabled=true", "auto_loop.projects=Cc", "auto_loop.limit=3"}));
	LAPILLI_CHECK(got.body.at("request").is_null());
	LAPILLI_CHECK(w.open_cards().empty());
	LAPILLI_CHECK(w.approval->loop_approved("site-a"));
	LAPILLI_CHECK(!w.approval->loop_approved("site-b"));
}

LAPILLI_TEST("締める変更はその場で効き、元へ戻しても認め直すまで緩まない") {
	World w;
	const auto full = body_of({on("auto_loop.enabled"), project("Cc"), project("Ex"), grant("auto_loop.limit", 5), offer()});
	w.send(full);
	w.approve();
	auto got = w.send(body_of({on("auto_loop.enabled"), project("Cc"), grant("auto_loop.limit", 3)}));
	LAPILLI_CHECK(got.body.at("request").is_null());
	LAPILLI_CHECK_EQ(got.body.at("revision").get<int>(), 2);
	LAPILLI_CHECK(keys(got.body.at("approved")) == Keys({"auto_loop.enabled=true", "auto_loop.projects=Cc", "auto_loop.limit=3"}));
	got = w.send(full);
	LAPILLI_CHECK_EQ(got.body.at("revision").get<int>(), 2);
	LAPILLI_CHECK(keys(got.body.at("approved")) == Keys({"auto_loop.enabled=true", "auto_loop.projects=Cc", "auto_loop.limit=3"}));
	LAPILLI_CHECK_EQ(w.own_view().at("request").at("added").size(), std::size_t{3});
	//枠を載せないのは 1 と同じ
	got = w.send(body_of({on("auto_loop.enabled")}));
	LAPILLI_CHECK(keys(got.body.at("approved")) == Keys({"auto_loop.enabled=true"}));
	//締めると緩めるが混ざれば、締める方だけが先に効く
	got = w.send(body_of({project("Zz")}));
	LAPILLI_CHECK(got.body.at("approved").empty());
	LAPILLI_CHECK_EQ(got.body.at("request").at("state").get<std::string>(), std::string("waiting"));
	LAPILLI_CHECK(!w.approval->loop_approved("site-a"));
	got = w.send(body_of({}));
	LAPILLI_CHECK(got.body.at("request").is_null());
	LAPILLI_CHECK(w.open_cards().empty());
}

LAPILLI_TEST("モデルは、足す物が混ざれば丸ごと待ち、外すだけならすぐ外す") {
	World w;
	const auto pin = grant("models.pins", Json{{"family", "claude"}, {"role", "review"}, {"modelId", "m-1"}});
	w.send(body_of({model("m-1"), model("m-2", 1), pin}));
	w.approve();
	auto got = w.send(body_of({on("chat.enabled"), model("m-2", 1), model("m-3", 2)}));
	LAPILLI_CHECK_EQ(got.body.at("approved").size(), std::size_t{3});	//前の 3 つのまま
	const auto request = w.own_view().at("request");
	LAPILLI_CHECK(request.at("added").size() == 2 && holds(request.at("added"), "「m-3」"));
	LAPILLI_CHECK(request.at("removed").size() == 2 && holds(request.at("removed"), "の役「review」のモデルを、「m-1」"));
	w.approve();
	got = w.send(body_of({on("chat.enabled"), model("m-2", 1), model("m-3", 2)}));
	LAPILLI_CHECK_EQ(got.body.at("approved").size(), std::size_t{3});
	LAPILLI_CHECK(got.body.at("request").is_null());
	got = w.send(body_of({on("chat.enabled"), model("m-3", 2)}));
	LAPILLI_CHECK_EQ(got.body.at("approved").size(), std::size_t{2});
	LAPILLI_CHECK(got.body.at("request").is_null());
}

LAPILLI_TEST("認められるのは、SSO で名乗った持ち主本人だけ") {
	World w;
	w.send(body_of({on("auto_loop.enabled")}));
	const auto id = w.own_view().at("request").at("requestId").get<std::string>();
	auto client = signed_in("user-a");
	client.client = "k-1";
	auto assistant = signed_in("user-a");
	assistant.assistant = http::AssistantActor{true, true};
	auto token = InboundSites::admin();
	token.viewer.user_id = "user-a";	//名乗りの無い利用者 ID だけでは通さない
	for (const auto& who : {http::RequestContext{}, InboundSites::admin(), InboundSites::user("user-a"), signed_in("user-b"), signed_in("boss", true), client, assistant, token}) {
		for (const char* action : {"approve", "decline"}) {
			const auto got = w.act(action, id, who);
			LAPILLI_CHECK_EQ(got.status, 403);
			LAPILLI_CHECK_EQ(got.error(), std::string("owner_only"));
		}
	}
	LAPILLI_CHECK_EQ(w.act("approve", id, signed_in("user-a"), "site-a", false).status, 403);	//別のサイトからの送信
	LAPILLI_CHECK_EQ(w.act("approve", id, signed_in("user-a"), "site-b").status, 403);
	LAPILLI_CHECK(!w.approval->loop_approved("site-a"));
	//持ち主の対応が無い拠点は、だれも認められない
	w.send(body_of({on("auto_loop.enabled")}), "site-c");
	const auto orphan = w.view(signed_in("boss", true)).at(1);
	LAPILLI_CHECK(orphan.at("ownerUserId").is_null() && !orphan.at("canDecide").get<bool>());
	LAPILLI_CHECK_EQ(w.act("approve", orphan.at("request").at("requestId").get<std::string>(), signed_in("boss", true), "site-c").status, 403);
	//見えるのは、管理者は全部、持ち主は自分の分
	LAPILLI_CHECK_EQ(w.view(signed_in("user-b")).size(), std::size_t{0});
	LAPILLI_CHECK_EQ(w.view(http::RequestContext{}).size(), std::size_t{0});
	LAPILLI_CHECK(!w.view(signed_in("boss", true)).at(0).at("canDecide").get<bool>());
	LAPILLI_CHECK_EQ(w.act("approve", id, signed_in("user-a", true)).status, 200);	//管理者でも、持ち主本人ならよい
}

LAPILLI_TEST("見ている間に変わっていれば断り、新しい中身を返す") {
	World w;
	w.send(body_of({project("Cc")}));
	const auto old = w.own_view().at("request").at("requestId").get<std::string>();
	const auto first_card = w.open_cards().at(0).id;
	w.send(body_of({project("Cc"), on("auto_loop.stampede")}));
	auto cards = w.open_cards();
	LAPILLI_CHECK_EQ(cards.size(), std::size_t{1});
	LAPILLI_CHECK(cards[0].id != first_card);
	LAPILLI_CHECK(w.cards->find(first_card)->state == control_cards::CardState::closed);
	const auto got = w.act("approve", old, signed_in("user-a"));
	LAPILLI_CHECK_EQ(got.status, 409);
	LAPILLI_CHECK_EQ(got.error(), std::string("request_changed"));
	LAPILLI_CHECK(holds(got.body.at("site").at("request").at("added"), "スタンピード"));
	LAPILLI_CHECK(w.send(body_of({project("Cc"), on("auto_loop.stampede")})).body.at("approved").empty());
	w.approve();
	//もう待っている物が無い・ほかの拠点の名前
	LAPILLI_CHECK_EQ(w.act("approve", old, signed_in("user-a")).status, 409);
	LAPILLI_CHECK(w.act("approve", old, signed_in("user-b"), "site-b").body.at("site").is_null());
	LAPILLI_CHECK_EQ(w.act("approve", "", signed_in("user-a")).status, 409);
}

LAPILLI_TEST("断れば、一覧が変わるまで聞き直さない。気が変われば同じ物を認められる") {
	World w;
	const auto body = body_of({on("auto_loop.enabled")});
	w.send(body);
	const auto id = w.own_view().at("request").at("requestId").get<std::string>();
	LAPILLI_CHECK_EQ(w.act("decline", id, signed_in("user-a")).status, 200);
	LAPILLI_CHECK(w.open_cards().empty());
	auto got = w.send(body);
	LAPILLI_CHECK_EQ(got.body.at("request").at("state").get<std::string>(), std::string("declined"));
	LAPILLI_CHECK(got.body.at("approved").empty());
	LAPILLI_CHECK(w.open_cards().empty());
	got = w.send(body_of({on("auto_loop.enabled"), project("Cc")}));
	LAPILLI_CHECK_EQ(got.body.at("request").at("state").get<std::string>(), std::string("waiting"));
	LAPILLI_CHECK_EQ(w.open_cards().size(), std::size_t{1});
	const auto next = got.body.at("request").at("requestId").get<std::string>();
	w.act("decline", next, signed_in("user-a"));
	LAPILLI_CHECK_EQ(w.act("approve", next, signed_in("user-a")).status, 200);
	LAPILLI_CHECK(w.approval->loop_approved("site-a"));
}

LAPILLI_TEST("取り消すと全部外れ、同じ一覧が届いても聞き直さない") {
	World w;
	const auto body = body_of({on("auto_loop.enabled"), project("Cc")});
	w.send(body);
	w.approve();
	LAPILLI_CHECK_EQ(w.act("revoke", "", signed_in("user-b")).status, 403);	//持ち主でなく、管理トークンも無い
	LAPILLI_CHECK_EQ(w.act("revoke", "", signed_in("user-a"), "site-a", false).status, 403);
	auto client = InboundSites::admin();
	client.client = "k-1";
	LAPILLI_CHECK_EQ(w.act("revoke", "", client).status, 403);
	LAPILLI_CHECK(w.approval->loop_approved("site-a"));
	LAPILLI_CHECK_EQ(w.act("revoke", "", signed_in("user-a")).status, 200);
	LAPILLI_CHECK(!w.approval->loop_approved("site-a"));
	auto got = w.send(body);
	LAPILLI_CHECK_EQ(got.body.at("revision").get<int>(), 2);
	LAPILLI_CHECK(got.body.at("approved").empty());
	LAPILLI_CHECK_EQ(got.body.at("request").at("state").get<std::string>(), std::string("declined"));
	LAPILLI_CHECK(w.open_cards().empty());
	w.approve();
	LAPILLI_CHECK(w.approval->loop_approved("site-a"));
	//管理者は取り消しだけできる
	LAPILLI_CHECK_EQ(w.act("revoke", "", InboundSites::admin()).status, 200);
	LAPILLI_CHECK(!w.approval->loop_approved("site-a"));
	LAPILLI_CHECK_EQ(w.act("revoke", "", InboundSites::admin(), "site-b").error(), std::string("site_not_found"));
}

LAPILLI_TEST("登録し直しと持ち主の交代では認め直しになり、revision は小さくならない") {
	World w;
	const auto body = body_of({on("auto_loop.enabled")});
	w.send(body);
	w.approve();
	w.approval->forget("site-a");
	LAPILLI_CHECK(!w.approval->loop_approved("site-a"));
	auto got = w.send(body);
	LAPILLI_CHECK_EQ(got.body.at("revision").get<int>(), 2);
	LAPILLI_CHECK_EQ(got.body.at("request").at("state").get<std::string>(), std::string("waiting"));
	w.approve();
	//起動し直しても、持ち主が同じなら残る
	w.restart();
	LAPILLI_CHECK(w.approval->loop_approved("site-a"));
	w.net.owners["site-a"] = "user-new";
	w.restart();
	LAPILLI_CHECK(!w.approval->loop_approved("site-a"));
	got = w.send(body);
	LAPILLI_CHECK_EQ(got.body.at("revision").get<int>(), 4);
	LAPILLI_CHECK_EQ(got.body.at("request").at("state").get<std::string>(), std::string("waiting"));
	LAPILLI_CHECK(w.open_cards().at(0).owner_user_id == std::optional<std::string>("user-new"));
	LAPILLI_CHECK_EQ(w.act("approve", got.body.at("request").at("requestId").get<std::string>(), signed_in("user-a")).status, 403);
}

LAPILLI_TEST("見せる文は値を省かず、見えない文字は番号で出す") {
	World w;
	const std::string sha(64, 'b');
	const std::string label = "運用\u202E改善\u200B";
	w.send(body_of({offer(sha), grant("auto_loop.categories", label), on("curation.scheduled"), model("m-1", 7)}));
	const auto added = w.own_view().at("request").at("added");
	LAPILLI_CHECK_EQ(added.size(), std::size_t{4});
	LAPILLI_CHECK(holds(added, sha) && holds(added, "「review」の版 3") && holds(added, "「hq」"));
	LAPILLI_CHECK(holds(added, "「運用〈U+202E〉改善〈U+200B〉」"));
	LAPILLI_CHECK(holds(added, "「m-1」を入れる (並び順 7)"));
}

LAPILLI_TEST("組み立て: 旗には DB が要り、登録の消えた拠点の作業は渡さない") {
	InboundSites net{kStart};
	app::NexusSettingsRuntimeDeps settings;
	settings.enabled = true;
	settings.log = [](const std::string&) {};
	bool refused = false;
	try {
		app::NexusSettingsRuntime without_db(settings);
	} catch (const std::runtime_error&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
	settings.open_db = [&] { return net.files.open(); };
	app::NexusSettingsRuntime runtime(settings);
	LAPILLI_CHECK(!runtime.loop_approved());
	http::RouteDeps routes;
	routes.nexus.sites = &net.sites;
	routes.nexus.owners = net.owners;
	routes.nexus.now_ms = [&] { return net.now; };
	routes.nexus.new_id = [] { return std::string("id"); };
	routes.federation_sites.disconnect_site = [](const std::string&) {};
	runtime.connect(routes);
	const auto send = [&] { return answer_of(http::handle_nexus_settings(routes.nexus_settings, net.signed_request("site-a", "POST", kPath, body_of({on("auto_loop.enabled")}).dump()), {})).body; };
	const auto id = send().at("request").at("requestId").get<std::string>();
	const auto approved = runtime.loop_approved();
	LAPILLI_CHECK(approved && !approved("site-a"));
	LAPILLI_CHECK(routes.nexus_settings.approval->decide("site-a", id, nexus::SettingsApproval::Action::Approve, "user-a").done);
	LAPILLI_CHECK(approved("site-a"));
	routes.federation_sites.disconnect_site("site-a");
	LAPILLI_CHECK(!approved("site-a"));
}
