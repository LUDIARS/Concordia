// Domain: custom-frontend
// 登録簿: 登録の検査、資格の受け渡しと入れ替え、接続の寿命、操作の控え、下書き。
#include "custom_frontend/world.hpp"

using namespace concordia::test;

LAPILLI_TEST("契約で使える操作には、人の権限が要る物が 1 つも無い") {
	for (const auto& operation : front_operations()) {
		if (operation.listed != nullptr) LAPILLI_CHECK(concordia::interfaces::offered_to_assistant(*operation.listed));
	}
	LAPILLI_CHECK(find_front_operation("cards.list") != nullptr);
	LAPILLI_CHECK(find_front_operation("workflows.draft") != nullptr);
	for (const auto& operation : concordia::interfaces::catalog()) {
		if (operation.level == concordia::interfaces::Level::Human) LAPILLI_CHECK(find_front_operation(operation.name()) == nullptr);
	}
	for (const char* name : {"workflows.activate", "workflows.stop", "workflows.save", "runs.start", ""}) LAPILLI_CHECK(find_front_operation(name) == nullptr);
	LAPILLI_CHECK(is_front_grant("cards:read"));
	LAPILLI_CHECK(!is_front_grant("cards:human"));
	LAPILLI_CHECK(!is_front_grant("*"));
}

LAPILLI_TEST("設定は 2 つそろった時だけ読む") {
	LAPILLI_CHECK(!read_front_config(env_of(Json::object())).value());
	const auto good = read_front_config(env_of({{"CONCORDIA_FRONT_URL", "https://front.example"}, {"CONCORDIA_FRONT_PORT", "11300"}})).value();
	LAPILLI_CHECK_EQ(good->url.base, "https://front.example");
	LAPILLI_CHECK_EQ(good->port, 11300);
	for (const auto& bad : std::vector<Json>{{{"CONCORDIA_FRONT_URL", "https://front.example"}}, {{"CONCORDIA_FRONT_PORT", "11300"}}, {{"CONCORDIA_FRONT_URL", "http://front.example"}, {"CONCORDIA_FRONT_PORT", "1"}},
			 {{"CONCORDIA_FRONT_URL", "https://front.example/x"}, {"CONCORDIA_FRONT_PORT", "1"}}, {{"CONCORDIA_FRONT_URL", "https://front.example"}, {"CONCORDIA_FRONT_PORT", "0"}}}) LAPILLI_CHECK(!read_front_config(env_of(bad)));
}

LAPILLI_TEST("登録は、決まった形の名前・発信元・戻り先・許可だけを受け、承認されるまで待つ") {
	FrontWorld world;
	const AppAsk good{.name = " 画面 ", .kind = Kind::site, .shared = false, .origin = kOrigin, .redirect = kBack, .grants = {"loops:read", "cards:read"}};
	const auto made = world.book().register_app(good, "alice").value();
	LAPILLI_CHECK_EQ(made.name, "画面");
	LAPILLI_CHECK(made.state == AppState::waiting);
	LAPILLI_CHECK(!world.book().open_origin(kOrigin));
	const auto reason = [&](auto change) {
		auto ask = good;
		change(ask);
		const auto told = world.book().register_app(ask, "alice");
		return told ? std::string("ok") : told.error();
	};
	LAPILLI_CHECK_EQ(reason([](AppAsk& a) { a.name = "  "; }), "invalid_name");
	LAPILLI_CHECK_EQ(reason([](AppAsk& a) { a.grants = {}; }), "invalid_grants");
	LAPILLI_CHECK_EQ(reason([](AppAsk& a) { a.grants = {"settings:write"}; }), "invalid_grants");
	LAPILLI_CHECK_EQ(reason([](AppAsk& a) { a.origin = "http://my-screen.example"; }), "invalid_origin");
	LAPILLI_CHECK_EQ(reason([](AppAsk& a) { a.origin = "*"; }), "invalid_origin");
	LAPILLI_CHECK_EQ(reason([](AppAsk& a) { a.origin = "null"; }), "invalid_origin");
	for (const char* back : {"https://evil.example/callback", "https://my-screen.example/callback?x=1", "https://my-screen.example/callback#x", "https://u:p@my-screen.example/callback", "javascript:alert(1)", ""}) {
		LAPILLI_CHECK_EQ(reason([&](AppAsk& a) { a.redirect = back; }), "invalid_redirect");
	}
	LAPILLI_CHECK_EQ(reason([](AppAsk& a) { a.kind = Kind::artifact; }), "invalid_origin");
	LAPILLI_CHECK_EQ(world.book().register_app(good, "").error(), "login_required");
	LAPILLI_CHECK(world.book().approve(made.id, "bob"));
	LAPILLI_CHECK(!world.book().approve(made.id, "bob"));
	LAPILLI_CHECK(world.book().open_origin(kOrigin));
	LAPILLI_CHECK_EQ(world.book().app(made.id)->decided_by, "bob");
}

LAPILLI_TEST("認可コードは、合う相手が 1 分以内に 1 度だけ使える") {
	FrontWorld world;
	const auto app = world.approved(Kind::site);
	const auto code = [&] { return world.book().new_code({.user = "alice", .client = app.id, .redirect = kBack, .challenge = kChallenge}); };
	const auto first = code();
	LAPILLI_CHECK(world.book().redeem(first, app.id, kBack, kVerifier).has_value());
	LAPILLI_CHECK(!world.book().redeem(first, app.id, kBack, kVerifier));
	LAPILLI_CHECK(!world.book().redeem(code(), "front_other", kBack, kVerifier));
	LAPILLI_CHECK(!world.book().redeem(code(), app.id, kOrigin + "/other", kVerifier));
	LAPILLI_CHECK(!world.book().redeem(code(), app.id, kBack, std::string(64, 'w')));
	LAPILLI_CHECK(!world.book().redeem(code(), app.id, kBack, ""));
	//間違えて使ったコードは、正しく送り直しても使えない
	const auto spoiled = code();
	LAPILLI_CHECK(!world.book().redeem(spoiled, app.id, kBack, std::string(64, 'w')));
	LAPILLI_CHECK(!world.book().redeem(spoiled, app.id, kBack, kVerifier));
	const auto late = code();
	world.now += kCodeMs;
	LAPILLI_CHECK(!world.book().redeem(late, app.id, kBack, kVerifier));
}

LAPILLI_TEST("資格は 15 分で切れ、更新のたびに替わり、古い更新の資格が来たら全部止まる") {
	FrontWorld world;
	const auto app = world.approved(Kind::site);
	const auto first = world.pass(app.id);
	const auto pass = world.book().open_pass(first.access).value();
	LAPILLI_CHECK_EQ(pass.user, "alice");
	LAPILLI_CHECK(!pass.connector());
	LAPILLI_CHECK(!world.book().open_pass(first.refresh));
	LAPILLI_CHECK(!world.book().open_pass(""));
	world.now += kAccessMs;
	LAPILLI_CHECK(!world.book().open_pass(first.access));
	LAPILLI_CHECK(!world.book().refresh(first.refresh, kConnectorClient));
	const auto second = world.book().refresh(first.refresh, app.id).value();
	LAPILLI_CHECK_EQ(world.book().open_pass(second.access)->id, pass.id);
	//答えが届かずに送り直しただけなら、続けられる
	world.now += 1'000;
	const auto third = world.book().refresh(first.refresh, app.id).value();
	LAPILLI_CHECK(!world.book().open_pass(second.access));
	const auto opened = world.book().connect(app, *world.book().open_pass(third.access), "v1");
	world.now += kRefreshGraceMs + 1'000;
	LAPILLI_CHECK(!world.book().refresh(first.refresh, app.id));
	LAPILLI_CHECK(!world.book().open_pass(third.access));
	LAPILLI_CHECK(!world.book().refresh(third.refresh, app.id));
	LAPILLI_CHECK(!world.book().connection_live(opened.connection.id));
	LAPILLI_CHECK_EQ(world.book().ended(1).at(0).at("end_reason"), "refresh_reused");
}

LAPILLI_TEST("資格の全体の長さは、静的な画面で 12 時間、コネクタで 30 日") {
	FrontWorld world;
	const auto app = world.approved(Kind::site);
	auto site = world.pass(app.id);
	auto connector = world.pass(kConnectorClient);
	LAPILLI_CHECK(world.book().open_pass(connector.access)->connector());
	world.now += kSitePassMs;
	LAPILLI_CHECK(!world.book().refresh(site.refresh, app.id));
	connector = world.book().refresh(connector.refresh, kConnectorClient).value();
	world.now += kConnectorPassMs - kSitePassMs;
	LAPILLI_CHECK(!world.book().refresh(connector.refresh, kConnectorClient));
}

LAPILLI_TEST("DB には、資格・合言葉・鍵の平文が残らない") {
	FrontWorld world;
	const auto app = world.approved(Kind::relay);
	const auto key = world.book().new_key(app.id, "alice").value();
	const auto issued = world.pass(app.id);
	const auto opened = world.book().connect(app, *world.book().open_pass(issued.access), "");
	auto db = world.data.open();
	for (const char* table : {"front_apps", "front_passes", "front_connections", "front_used_refresh"}) {
		auto rows = db.prepare(std::string("SELECT * FROM ") + table);
		rows.for_each([&](const lapilli::sqlite::Statement& row) {
			for (int i = 0; i < row.column_count(); ++i) {
				const auto text = row.column_is_null(i) ? std::string() : row.column_text(i);
				for (const auto& secret : {key, issued.access, issued.refresh, opened.session}) LAPILLI_CHECK(text.find(secret.substr(4)) == std::string::npos);
			}
		});
	}
}

LAPILLI_TEST("サーバ側のある画面は鍵が要り、作り直すと前の資格が終わる") {
	FrontWorld world;
	auto& book = world.book();
	const auto waiting = world.registered(Kind::relay);
	LAPILLI_CHECK(!book.new_key(waiting.id, "alice"));
	const auto app = world.approved(Kind::relay);
	LAPILLI_CHECK(!book.client_ok(app.id, ""));
	LAPILLI_CHECK(!book.new_key(app.id, "bob"));
	const auto first = book.new_key(app.id, "alice").value();
	LAPILLI_CHECK(book.app(app.id)->keyed);
	LAPILLI_CHECK(book.client_ok(app.id, first));
	LAPILLI_CHECK(!book.client_ok(app.id, first + "x"));
	const auto issued = world.pass(app.id);
	const auto second = book.new_key(app.id, "alice").value();
	LAPILLI_CHECK(!book.client_ok(app.id, first));
	LAPILLI_CHECK(book.client_ok(app.id, second));
	LAPILLI_CHECK(!book.open_pass(issued.access));
	//ほかの種類は鍵を持たない。知らない相手と、止めた画面は通らない
	const auto site = world.approved(Kind::site);
	LAPILLI_CHECK(book.client_ok(site.id, ""));
	LAPILLI_CHECK(!book.client_ok(site.id, "cfk_x"));
	LAPILLI_CHECK(!book.new_key(site.id, "alice"));
	LAPILLI_CHECK(book.client_ok(kConnectorClient, ""));
	LAPILLI_CHECK(!book.client_ok("front_none", ""));
	LAPILLI_CHECK(book.stop(app.id, "admin"));
	LAPILLI_CHECK(!book.client_ok(app.id, second));
}

LAPILLI_TEST("接続は、資格と合言葉の両方が要り、1 時間使わなければ終わる") {
	FrontWorld world;
	auto& book = world.book();
	const auto app = world.approved(Kind::site);
	const auto pass = book.open_pass(world.pass(app.id).access).value();
	const auto other = book.open_pass(world.pass(app.id).access).value();
	const auto opened = book.connect(app, pass, "v1");
	LAPILLI_CHECK_EQ(book.find(opened.session, pass.id)->id, opened.connection.id);
	LAPILLI_CHECK(!book.find(opened.session, other.id));
	LAPILLI_CHECK(!book.find("cfs_wrong", pass.id));
	LAPILLI_CHECK_EQ(book.connections().size(), 1U);
	world.now += kIdleMs;
	LAPILLI_CHECK(book.find(opened.session, pass.id).has_value());
	LAPILLI_CHECK_EQ(book.connections().at(0).last_seen_at, world.now.load());
	world.now += kIdleMs + 1;
	LAPILLI_CHECK(!book.find(opened.session, pass.id));
	LAPILLI_CHECK(book.connections().empty());
	book.sweep();
	LAPILLI_CHECK_EQ(book.ended(5).at(0).at("end_reason"), "idle");
	//同じ画面を開き直し続けても、溜まらない
	for (int i = 0; i < 12; ++i) (void)book.connect(app, other, "");
	LAPILLI_CHECK_EQ(book.connections().size(), 8U);
	world.now += kIdleMs + 1;
	book.sweep();
	LAPILLI_CHECK_EQ(book.ended(50).size(), 13U);
	world.now += kKeepMs + 1;
	book.sweep();
	LAPILLI_CHECK(book.ended(5).empty());
}

LAPILLI_TEST("画面を止める・人の資格を取り消すと、その接続と資格だけが終わる") {
	FrontWorld world;
	auto& book = world.book();
	const auto app = world.approved(Kind::site, {"cards:read"}, "alice", true);
	const auto art = world.approved(Kind::artifact);
	const auto site_pass = book.open_pass(world.pass(app.id).access).value();
	const auto claude = book.open_pass(world.pass(kConnectorClient).access).value();
	const auto bob = book.open_pass(world.pass(app.id, "bob").access).value();
	const auto a = book.connect(app, site_pass, "");
	const auto b = book.connect(art, claude, "");
	const auto c = book.connect(app, bob, "");
	LAPILLI_CHECK_EQ(book.people().size(), 2U);
	LAPILLI_CHECK_EQ(book.end_person("bob", "admin"), 1U);
	LAPILLI_CHECK(!book.connection_live(c.connection.id));
	LAPILLI_CHECK(!book.pass_live(bob.id));
	LAPILLI_CHECK(book.connection_live(a.connection.id));
	LAPILLI_CHECK(book.stop(app.id, "admin"));
	LAPILLI_CHECK(!book.connection_live(a.connection.id));
	LAPILLI_CHECK(!book.pass_live(site_pass.id));
	LAPILLI_CHECK(book.connection_live(b.connection.id));
	LAPILLI_CHECK(book.pass_live(claude.id));
	LAPILLI_CHECK(!book.open_origin(kOrigin));
}

LAPILLI_TEST("取り消し・停止・鍵の作り直しの前に出したコードからは、もう資格ができない") {
	FrontWorld world;
	auto& book = world.book();
	const auto app = world.approved(Kind::site, {"cards:read"}, "alice", true);
	const auto relay = world.approved(Kind::relay);
	const auto code = [&](const std::string& user, const std::string& client) { return book.new_code({.user = user, .client = client, .redirect = kBack, .challenge = kChallenge}); };
	const auto redeemed = [&](const std::string& one, const std::string& client) { return book.redeem(one, client, kBack, kVerifier).has_value(); };
	const auto alice = code("alice", app.id);
	const auto bob = code("bob", app.id);
	LAPILLI_CHECK_EQ(book.end_person("bob", "admin"), 0U);
	LAPILLI_CHECK(!redeemed(bob, app.id));
	LAPILLI_CHECK(redeemed(alice, app.id));
	const auto before = code("alice", relay.id);
	LAPILLI_CHECK(book.new_key(relay.id, "alice").has_value());
	LAPILLI_CHECK(!redeemed(before, relay.id));
	const auto late = code("alice", app.id);
	LAPILLI_CHECK(book.stop(app.id, "admin"));
	LAPILLI_CHECK(!redeemed(late, app.id));
}

LAPILLI_TEST("登録の数の上限に、止めた物は入らず、止めて 90 日たった物は消える") {
	FrontWorld world;
	auto& book = world.book();
	const auto first = world.approved(Kind::artifact);
	for (int i = 1; i < 20; ++i) (void)world.registered(Kind::artifact);
	const AppAsk ask{.name = "もう1つ", .kind = Kind::artifact, .shared = false, .origin = {}, .redirect = {}, .grants = {"cards:read"}};
	LAPILLI_CHECK_EQ(book.register_app(ask, "alice").error(), "too_many_fronts");
	LAPILLI_CHECK(book.stop(first.id, "admin"));
	LAPILLI_CHECK(book.register_app(ask, "alice").has_value());
	book.sweep();
	LAPILLI_CHECK(book.app(first.id).has_value());
	world.now += kKeepMs + 1;
	book.sweep();
	LAPILLI_CHECK(!book.app(first.id).has_value());
	LAPILLI_CHECK_EQ(book.apps().size(), 20U);
}

LAPILLI_TEST("同じ requestId は 1 回だけ。途中で落ちた物は「分からない」になり、やり直さない") {
	FrontWorld world;
	const auto app = world.approved(Kind::site);
	const auto pass = world.book().open_pass(world.pass(app.id).access).value();
	const auto who = world.book().connect(app, pass, "").connection;
	using State = Book::Act::State;
	LAPILLI_CHECK(world.book().begin_act(who, "r1", "work.propose", "h").state == State::fresh);
	LAPILLI_CHECK(world.book().begin_act(who, "r1", "work.propose", "h").state == State::unknown);	//答えの無いまま終わった物
	LAPILLI_CHECK(world.book().begin_act(who, "r1", "work.propose", "other").state == State::different);
	world.book().finish_act(who, "r1", {201, Json{{"id", "x"}}});
	const auto again = world.book().begin_act(who, "r1", "work.propose", "h");
	LAPILLI_CHECK(again.state == State::done);
	LAPILLI_CHECK_EQ(again.answer.status, 201);
	LAPILLI_CHECK_EQ(again.answer.body, (Json{{"id", "x"}}));
	LAPILLI_CHECK(world.book().begin_act(who, "r2", "work.propose", "h").state == State::fresh);
	world.open();	//Cc の起動し直し
	LAPILLI_CHECK(world.book().begin_act(who, "r2", "work.propose", "h").state == State::unknown);
	LAPILLI_CHECK(world.book().begin_act(who, "r1", "work.propose", "h").state == State::done);
	LAPILLI_CHECK_EQ(world.book().connections().size(), 1U);	//接続は起動し直しても残る
}
