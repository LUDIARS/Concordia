// Domain: federation-join
// 申請の控え: 申請の検査、状態の移り方、1 度だけの受け取り、期限、登録簿との釣り合い。
#include "federation_join/world.hpp"

#include <thread>

using namespace concordia;
using namespace concordia::test;

LAPILLI_TEST("設定は 3 つそろった時だけ読む") {
	LAPILLI_CHECK(!read_join_config(env_of(Json::object())).value());
	const Json whole{{"CONCORDIA_FEDERATION_ENTRANCE_URL", "https://link.example"}, {"CONCORDIA_FEDERATION_ENTRANCE_PORT", "11310"}, {"CONCORDIA_FEDERATION_ENTRANCE_WS_PORT", "11311"}};
	const auto good = read_join_config(env_of(whole)).value();
	LAPILLI_CHECK_EQ(good->url.host, "link.example");
	LAPILLI_CHECK_EQ(good->ws_port, 11311);
	const auto fails = [&](const char* name, const Json& value) {
		auto env = whole;
		if (value.is_null()) env.erase(name);
		else env[name] = value;
		return !read_join_config(env_of(env)).has_value();
	};
	for (const char* name : {"CONCORDIA_FEDERATION_ENTRANCE_URL", "CONCORDIA_FEDERATION_ENTRANCE_PORT", "CONCORDIA_FEDERATION_ENTRANCE_WS_PORT"}) LAPILLI_CHECK(fails(name, nullptr));
	LAPILLI_CHECK(fails("CONCORDIA_FEDERATION_ENTRANCE_URL", "http://link.example"));
	LAPILLI_CHECK(fails("CONCORDIA_FEDERATION_ENTRANCE_URL", "https://link.example/federation"));
	LAPILLI_CHECK(fails("CONCORDIA_FEDERATION_ENTRANCE_WS_PORT", "11310"));
}

LAPILLI_TEST("申請しただけでは、拠点の登録簿に何も書かれない") {
	JoinWorld world;
	const Applicant dots;
	const auto join = world.book().apply(dots.ask()).value();
	LAPILLI_CHECK(join.state == State::pending);
	LAPILLI_CHECK_EQ(join.scope, "connect");
	LAPILLI_CHECK(!world.sites().find("dots-cloud"));
	LAPILLI_CHECK_EQ(world.book().claim(join.id, dots.claim_key, dots.claim_id).error(), "not_approved");
	LAPILLI_CHECK(world.book().approve(join.id, join.code, "owner-1").has_value());
	LAPILLI_CHECK(!world.sites().find("dots-cloud"));	//認めただけでも、まだ出さない
}

LAPILLI_TEST("申請の形が合わない物は受けない") {
	JoinWorld world;
	const auto why = [&](auto change) {
		Applicant who;
		auto ask = who.ask();
		change(ask);
		const auto made = world.book().apply(ask);
		return made ? std::string("ok") : made.error();
	};
	LAPILLI_CHECK_EQ(why([](Ask&) {}), "ok");
	for (const char* site : {"", "a", "Dots", "-dots", "dots_cloud", "dots cloud"}) LAPILLI_CHECK_EQ(why([&](Ask& a) { a.site_id = site; }), "invalid_site_id");
	for (const char* name : {"", "  ", "a\nb", "ab\u202ecd"}) LAPILLI_CHECK_EQ(why([&](Ask& a) { a.name = name; }), "invalid_name");
	LAPILLI_CHECK_EQ(why([](Ask& a) { a.name = std::string(61, 'x'); }), "invalid_name");
	LAPILLI_CHECK_EQ(why([](Ask& a) { a.claim_challenge = a.poll_challenge; }), "invalid_challenge");
	LAPILLI_CHECK_EQ(why([](Ask& a) { a.claim_challenge = "short"; }), "invalid_challenge");
	LAPILLI_CHECK_EQ(why([](Ask& a) { a.version = std::string(61, 'x'); }), "invalid_body");
}

LAPILLI_TEST("同じ申請の送り直しは 1 つにまとまり、鍵の使い回しは断る") {
	JoinWorld world;
	const Applicant dots;
	const auto first = world.book().apply(dots.ask()).value();
	const auto again = world.book().apply(dots.ask()).value();
	LAPILLI_CHECK_EQ(first.id, again.id);
	LAPILLI_CHECK_EQ(first.code, again.code);
	LAPILLI_CHECK_EQ(world.book().list().size(), std::size_t{1});
	auto other = dots.ask();
	other.site_id = "another";
	LAPILLI_CHECK_EQ(world.book().apply(other).error(), "challenge_used");
	LAPILLI_CHECK(world.book().deny(first.id, "owner-1"));
	LAPILLI_CHECK_EQ(world.book().apply(dots.ask()).error(), "challenge_used");
}

LAPILLI_TEST("待っている申請の数に上限があり、終われば空く") {
	JoinWorld world;
	std::vector<Join> joins;
	for (std::size_t i = 0; i < kMaxOpen; ++i) joins.push_back(world.book().apply(Applicant{}.ask()).value());
	LAPILLI_CHECK_EQ(world.book().apply(Applicant{}.ask()).error(), "too_many_joins");
	LAPILLI_CHECK(world.book().deny(joins[0].id, "owner-1"));
	LAPILLI_CHECK(world.book().apply(Applicant{}.ask()).has_value());
	world.now += kPendingMs;
	LAPILLI_CHECK(world.book().apply(Applicant{}.ask()).has_value());
}

LAPILLI_TEST("問い合わせと受け取りは、それぞれの鍵を持つ相手だけができる") {
	JoinWorld world;
	const Applicant dots;
	const Applicant thief;
	const auto join = world.book().apply(dots.ask()).value();
	LAPILLI_CHECK(world.book().poll(join.id, dots.poll_key).has_value());
	LAPILLI_CHECK(!world.book().poll(join.id, thief.poll_key));
	LAPILLI_CHECK(!world.book().poll(join.id, dots.claim_key));
	LAPILLI_CHECK(!world.book().poll(join.id, ""));
	LAPILLI_CHECK(!world.book().poll(join.id, Applicant::challenge(dots.poll_key)));	//表に残る値では通らない
	LAPILLI_CHECK(world.book().approve(join.id, join.code, "owner-1").has_value());
	LAPILLI_CHECK_EQ(world.book().claim(join.id, thief.claim_key, thief.claim_id).error(), "unknown_join");
	LAPILLI_CHECK_EQ(world.book().claim(join.id, dots.poll_key, dots.claim_id).error(), "unknown_join");
	LAPILLI_CHECK_EQ(world.book().claim(join.id, Applicant::challenge(dots.claim_key), dots.claim_id).error(), "unknown_join");
	LAPILLI_CHECK(!world.book().cancel(join.id, thief.poll_key));
	LAPILLI_CHECK(world.sites().verify_token("dots-cloud", world.book().claim(join.id, dots.claim_key, dots.claim_id).value().token));
}

LAPILLI_TEST("受け取りは 1 度だけ。答えが届かなかった送り直しにだけ、つながるまでの短い間、同じ物を返す") {
	JoinWorld world;
	const Applicant dots;
	const auto join = world.book().apply(dots.ask()).value();
	LAPILLI_CHECK(world.book().approve(join.id, join.code, "owner-1").has_value());
	const auto token = world.book().claim(join.id, dots.claim_key, dots.claim_id).value().token;
	const auto again = world.book().claim(join.id, dots.claim_key, dots.claim_id).value();
	LAPILLI_CHECK_EQ(again.token, token);
	LAPILLI_CHECK(again.again);
	LAPILLI_CHECK_EQ(world.book().claim(join.id, dots.claim_key, std::string(22, 'z')).error(), "already_claimed");
	world.now += kRepeatMs + 1;
	LAPILLI_CHECK_EQ(world.book().claim(join.id, dots.claim_key, dots.claim_id).error(), "already_claimed");
	world.now -= kRepeatMs;
	LAPILLI_CHECK(world.book().claim(join.id, dots.claim_key, dots.claim_id).has_value());
	world.book().connected("dots-cloud");
	LAPILLI_CHECK_EQ(world.book().claim(join.id, dots.claim_key, dots.claim_id).error(), "already_claimed");
}

LAPILLI_TEST("受け取りが重なっても、資格は 1 つしか出ない") {
	JoinWorld world;
	const Applicant dots;
	const auto join = world.book().apply(dots.ask()).value();
	LAPILLI_CHECK(world.book().approve(join.id, join.code, "owner-1").has_value());
	std::atomic<int> fresh = 0;
	std::mutex mutex;
	std::set<std::string> tokens;
	std::vector<std::thread> threads;
	for (int i = 0; i < 8; ++i) {
		threads.emplace_back([&, i] {
			//半分は同じ番号の送り直し、半分は別の番号
			const auto given = world.book().claim(join.id, dots.claim_key, i % 2 == 0 ? dots.claim_id : std::string(22, static_cast<char>('a' + i)));
			if (!given) return;
			if (!given->again) ++fresh;
			const std::lock_guard lock(mutex);
			tokens.insert(given->token);
		});
	}
	for (auto& thread : threads) thread.join();
	LAPILLI_CHECK_EQ(fresh.load(), 1);
	LAPILLI_CHECK_EQ(tokens.size(), std::size_t{1});
	LAPILLI_CHECK(world.sites().verify_token("dots-cloud", *tokens.begin()));
}

LAPILLI_TEST("番号の違う申請は認められず、番号の書き方の違いは気にしない") {
	JoinWorld world;
	const Applicant dots;
	const auto join = world.book().apply(dots.ask()).value();
	LAPILLI_CHECK_EQ(join.code.size(), std::size_t{9});
	LAPILLI_CHECK_EQ(world.book().approve(join.id, "", "owner-1").error(), "wrong_code");
	LAPILLI_CHECK_EQ(world.book().approve(join.id, "AAAA-AAAA", "owner-1").error(), "wrong_code");
	std::string loose;
	for (const char c : join.code) loose += c == '-' ? ' ' : static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
	LAPILLI_CHECK(world.book().approve(join.id, " " + loose, "owner-1").has_value());
	LAPILLI_CHECK_EQ(world.book().approve(join.id, join.code, "owner-1").error(), "not_found_or_done");
	LAPILLI_CHECK_EQ(world.book().find(join.id)->decided_by, "owner-1");
}

LAPILLI_TEST("断った・やめた・期限切れ・取り消した申請からは受け取れない") {
	JoinWorld world;
	auto& book = world.book();
	const auto open = [&](const Applicant& who, bool approve) {
		const auto join = book.apply(who.ask()).value();
		if (approve) LAPILLI_CHECK(book.approve(join.id, join.code, "owner-1").has_value());
		return join;
	};
	const Applicant denied, cancelled, late, slow, taken_back;
	const auto a = open(denied, false);
	LAPILLI_CHECK(book.deny(a.id, "owner-1"));
	LAPILLI_CHECK_EQ(book.claim(a.id, denied.claim_key, denied.claim_id).error(), "denied");
	LAPILLI_CHECK_EQ(book.approve(a.id, a.code, "owner-1").error(), "not_found_or_done");
	const auto b = open(cancelled, true);
	LAPILLI_CHECK(book.cancel(b.id, cancelled.poll_key));
	LAPILLI_CHECK_EQ(book.claim(b.id, cancelled.claim_key, cancelled.claim_id).error(), "cancelled");
	const auto d = open(taken_back, true);
	LAPILLI_CHECK_EQ(book.revoke(d.id, "owner-2").value(), "");
	LAPILLI_CHECK_EQ(book.claim(d.id, taken_back.claim_key, taken_back.claim_id).error(), "revoked");
	const auto c = open(slow, true);
	world.now += kClaimMs;
	LAPILLI_CHECK_EQ(book.claim(c.id, slow.claim_key, slow.claim_id).error(), "expired");
	const auto e = open(late, false);
	world.now += kPendingMs;
	LAPILLI_CHECK_EQ(book.approve(e.id, e.code, "owner-1").error(), "not_found_or_done");
	LAPILLI_CHECK(book.poll(e.id, late.poll_key)->state == State::expired);
	LAPILLI_CHECK(!world.sites().find("dots-cloud"));
}

LAPILLI_TEST("受け取った後つながらなければ、資格を取り消す。つながった物は残る") {
	JoinWorld world;
	const Applicant lost;
	const auto lost_token = world.joined(lost);
	Applicant good;
	good.site = "other-cloud";
	const auto token = world.joined(good);
	world.book().connected("other-cloud");
	world.now += kFirstLinkMs - 1;
	LAPILLI_CHECK(world.book().sweep().empty());
	world.now += 1;
	world.runtime->sweep();
	LAPILLI_CHECK_EQ(world.cut, std::vector<std::string>{"dots-cloud"});
	LAPILLI_CHECK(!world.sites().verify_token("dots-cloud", lost_token));
	LAPILLI_CHECK(world.sites().verify_token("other-cloud", token));
}

LAPILLI_TEST("同じ拠点の新しい申請を認めて受け取ると、前の資格はその場で使えなくなる") {
	JoinWorld world;
	const Applicant before, after;
	const auto old_token = world.joined(before);
	world.book().connected("dots-cloud");
	const auto join = world.book().apply(after.ask()).value();
	LAPILLI_CHECK(world.sites().verify_token("dots-cloud", old_token));	//申請しただけでは変わらない
	LAPILLI_CHECK(world.book().approve(join.id, join.code, "owner-1").has_value());
	LAPILLI_CHECK(world.sites().verify_token("dots-cloud", old_token));
	const auto token = world.book().claim(join.id, after.claim_key, after.claim_id).value().token;
	LAPILLI_CHECK(token != old_token);
	LAPILLI_CHECK(!world.sites().verify_token("dots-cloud", old_token));
	LAPILLI_CHECK(world.sites().verify_token("dots-cloud", token));
	int claimed = 0, replaced = 0;
	for (const auto& row : world.book().list()) {
		claimed += row.state == State::claimed ? 1 : 0;
		replaced += row.state == State::replaced ? 1 : 0;
		//前の申請を取り消しても、新しい資格は消えない
		if (row.state == State::replaced) LAPILLI_CHECK(!world.book().revoke(row.id, "owner-1"));
	}
	LAPILLI_CHECK_EQ(claimed, 1);
	LAPILLI_CHECK_EQ(replaced, 1);
	LAPILLI_CHECK(world.sites().verify_token("dots-cloud", token));
}

LAPILLI_TEST("別の方法で登録した拠点は、申請で乗っ取れない") {
	JoinWorld world;
	const auto token = world.sites().create("dots-cloud", std::nullopt).value();
	const Applicant dots;
	const auto join = world.book().apply(dots.ask()).value();	//登録があることは、申請した相手に教えない
	LAPILLI_CHECK_EQ(world.book().approve(join.id, join.code, "owner-1").error(), "site_taken");
	LAPILLI_CHECK(world.sites().verify_token("dots-cloud", token));
	//認めた後に登録された時も、受け取りで上書きしない
	Applicant second;
	second.site = "late-site";
	const auto other = world.book().apply(second.ask()).value();
	LAPILLI_CHECK(world.book().approve(other.id, other.code, "owner-1").has_value());
	const auto registered = world.sites().create("late-site", std::nullopt).value();
	LAPILLI_CHECK_EQ(world.book().claim(other.id, second.claim_key, second.claim_id).error(), "site_taken");
	LAPILLI_CHECK(world.sites().verify_token("late-site", registered));
	LAPILLI_CHECK(!world.sites().scope("late-site"));
}

LAPILLI_TEST("開き直しても続き、DB には鍵と資格の平文が残らない") {
	JoinWorld world;
	const Applicant dots;
	const auto join = world.book().apply(dots.ask()).value();
	world.close();
	world.open();
	LAPILLI_CHECK(world.book().poll(join.id, dots.poll_key).has_value());
	LAPILLI_CHECK(world.book().approve(join.id, join.code, "owner-1").has_value());
	const auto token = world.book().claim(join.id, dots.claim_key, dots.claim_id).value().token;
	world.close();
	world.open();
	LAPILLI_CHECK_EQ(world.sites().scope("dots-cloud").value(), "connect");
	auto db = world.data.open();
	for (const char* table : {"federation_joins", "federation_sites"}) {
		auto rows = db.prepare(std::string("SELECT * FROM ") + table);
		rows.for_each([&](const lapilli::sqlite::Statement& row) {
			for (int i = 0; i < row.column_count(); ++i) {
				const auto text = row.column_is_null(i) ? std::string() : row.column_text(i);
				for (const auto& secret : {dots.poll_key, dots.claim_key, dots.claim_id, token}) LAPILLI_CHECK(text.find(secret) == std::string::npos);
			}
		});
	}
}

LAPILLI_TEST("終わった申請は 90 日で消え、使っている拠点の申請は残る") {
	JoinWorld world;
	const Applicant kept;
	(void)world.joined(kept);
	world.book().connected("dots-cloud");
	const auto gone = world.book().apply(Applicant{.site = "gone-site"}.ask()).value();
	LAPILLI_CHECK(world.book().deny(gone.id, "owner-1"));
	world.now += kKeepMs;
	LAPILLI_CHECK(world.book().sweep().empty());
	LAPILLI_CHECK_EQ(world.book().list().size(), std::size_t{1});
}
