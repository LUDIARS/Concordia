// Domain: nexus-intake
// 各自の Nexus が報告する作業の一覧 (計画の決定 71)。
//   画面が読む形は native/parity/fixtures/work_repos.json (native/parity/tools/work_repos.mjs で TS 版を動かした物) と照らす。
//   受ける形の検査・再送・自分だけと組織全体の見せ方・保存期間はここで確かめる。
#include "app/nexus_inbound.hpp"
#include "http/work_routes.hpp"
#include "nexus_inbound_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;

namespace {

struct Fixture {
	Json data = load_fixture("work_repos.json");
	InboundSites net{data.at("now").get<std::int64_t>()};
	nexus::WorkStore store{net.files.open(), 14};
	http::WorkRouteDeps deps;

	Fixture() {
		deps.sites = &net.sites;
		deps.enabled = true;
		deps.view = {&store, net.owners, [this] {
						 std::vector<nexus::MachineSite> out;
						 for (const auto& site : net.sites.list()) out.push_back({site.site_id, site.name, site.last_seen_at, false});
						 return out;
					 }, [this] { return net.now; }, false};
	}
	Answer send(const std::string& site, const Json& items, bool complete = true) {
		const auto body = Json{{"schemaVersion", 1}, {"complete", complete}, {"items", items}}.dump();
		return answer_of(http::handle_work(deps, net.signed_request(site, "POST", "/v1/nexus/work", body), {}));
	}
	Answer get(const std::string& target, const http::RequestContext& who) { return answer_of(http::handle_work(deps, InboundSites::request("GET", target), who)); }
	[[nodiscard]] Json work(const std::string& id, const std::string& title, const std::string& state, const Json& more = Json::object()) const {
		Json out{{"workId", id}, {"revision", 1}, {"projectKey", "Concordia"}, {"title", title}, {"state", state}, {"updatedAt", shared::format_iso_ms(net.now - 60000)}};
		out.update(more);
		return out;
	}
};

Json counts(const Json& some) {
	Json out{{"active", 0}, {"waiting", 0}, {"blocked", 0}, {"done", 0}, {"stopped", 0}, {"unknown", 0}};
	out.update(some);
	return out;
}

} // namespace

LAPILLI_TEST("画面の口: 鍵・並び・セッションの行は TS 版と同じ") {
	Fixture f;
	const auto now = f.net.now;
	for (const auto& work : f.data.at("works")) {
		f.net.now = work.at("received").get<std::int64_t>();
		LAPILLI_CHECK_EQ(f.send("site-a", Json::array({work.at("item")}), false).body.at("accepted"), Json(1));
	}
	f.net.now = now;
	auto got = f.get("/v1/work/repos", InboundSites::user("user-a")).body;
	const auto& expected = f.data.at("body");
	Json cache = Json::array();
	for (const auto& [key, value] : got.at("cache").items()) cache.push_back(key);
	LAPILLI_CHECK_EQ(cache, expected.at("cache"));
	LAPILLI_CHECK_EQ(got.at("repos").at(0).at("work_counts"), counts({{"active", 1}, {"waiting", 1}}));
	for (auto& repo : got.at("repos")) {
		LAPILLI_CHECK_EQ(repo.at("path"), repo.at("name"));	//場所は受けない。画面の鍵に名前を使う
		LAPILLI_CHECK_EQ(repo.at("worktrees"), Json::array());
		LAPILLI_CHECK(repo.at("branch").is_null());
		for (const char* key : {"path", "worktrees", "branch", "work_counts"}) repo.erase(key);
	}
	auto wanted = expected;
	wanted.erase("cache");
	got.erase("cache");
	LAPILLI_CHECK(same(got, wanted, "repos"));
}

LAPILLI_TEST("自分だけ: 本人の作業は題まで全部、他人の作業は題も件数も出ない") {
	Fixture f;
	f.send("site-a", Json::array({f.work("w-1", "受け口の追加", "active", {{"runId", "run-1"}, {"startedAt", shared::format_iso_ms(f.net.now - 120000)}})}));
	f.send("site-b", Json::array({f.work("w-1", "ほかの人の作業", "waiting")}));
	f.send("site-c", Json::array({f.work("w-9", "持ち主の分からない作業", "active")}));
	const auto mine = f.get("/v1/nexus/work", InboundSites::user("user-a")).body;
	LAPILLI_CHECK_EQ(mine.at("scope"), Json("mine"));
	LAPILLI_CHECK_EQ(mine.at("items").size(), std::size_t{1});
	const auto& item = mine.at("items").at(0);
	LAPILLI_CHECK_EQ(item.at("title"), Json("受け口の追加"));
	LAPILLI_CHECK_EQ(item.at("runId"), Json("run-1"));
	LAPILLI_CHECK_EQ(item.at("startedAt"), Json(shared::format_iso_ms(f.net.now - 120000)));
	//管理者でも、自分の拠点でなければ「自分だけ」には出ない
	LAPILLI_CHECK_EQ(f.get("/v1/nexus/work?scope=mine", InboundSites::admin()).body.at("items"), Json::array());
	LAPILLI_CHECK_EQ(f.get("/v1/nexus/work", InboundSites::user("nexus-site:site-c")).body.at("items"), Json::array());
	LAPILLI_CHECK_EQ(f.get("/v1/nexus/work?scope=all", InboundSites::admin()).error(), std::string("invalid_scope"));
}

LAPILLI_TEST("組織全体の既定: プロジェクトごとの件数と状態だけ。題・人・拠点・時刻は管理者にも出ない") {
	Fixture f;
	f.send("site-a", Json::array({f.work("w-1", "秘めた題A", "active"), f.work("w-2", "秘めた題B", "done")}));
	f.send("site-b", Json::array({f.work("w-1", "秘めた題C", "blocked"), f.work("w-3", "秘めた題D", "active", {{"projectKey", "Actio"}})}));
	auto loose = f.work("w-4", "秘めた題E", "active");
	loose.erase("projectKey");
	f.send("site-c", Json::array({loose}));
	const Json wanted = Json::array({Json{{"projectKey", "Actio"}, {"total", 1}, {"states", counts({{"active", 1}})}},
		Json{{"projectKey", "Concordia"}, {"total", 3}, {"states", counts({{"active", 1}, {"blocked", 1}, {"done", 1}})}}, Json{{"projectKey", nullptr}, {"total", 1}, {"states", counts({{"active", 1}})}}});
	for (const auto& who : {InboundSites::admin(), InboundSites::user("user-a"), http::RequestContext{}}) {
		const auto got = f.get("/v1/nexus/work?scope=org", who).body;
		LAPILLI_CHECK_EQ(got, (Json{{"schemaVersion", 1}, {"scope", "org"}, {"details", false}, {"projects", wanted}}));
	}
	//画面の口も同じ: 自分の作業だけがセッションの行になり、ほかは件数だけ
	const auto repos = f.get("/v1/work/repos", InboundSites::user("user-b")).body.at("repos");
	const auto text = repos.dump();
	LAPILLI_CHECK(text.find("秘めた題C") != std::string::npos);
	for (const char* hidden : {"秘めた題A", "秘めた題B", "秘めた題E", "site-a", "user-a", "PC site"}) LAPILLI_CHECK_EQ(text.find(hidden), std::string::npos);
	const auto admin = f.get("/v1/work/repos", InboundSites::admin()).body.at("repos");
	LAPILLI_CHECK_EQ(admin.size(), std::size_t{3});
	LAPILLI_CHECK_EQ(admin.dump().find("秘めた題"), std::string::npos);
	for (const auto& repo : admin) LAPILLI_CHECK(repo.at("updated_at").is_null());
}

LAPILLI_TEST("組織全体に題と名前も出す設定: 名乗った人にだけ出る") {
	Fixture f;
	f.deps.view.org_details = true;
	f.send("site-a", Json::array({f.work("w-1", "受け口の追加", "active")}));
	const auto got = f.get("/v1/nexus/work?scope=org", InboundSites::user("user-b")).body;
	LAPILLI_CHECK_EQ(got.at("details"), Json(true));
	const auto& item = got.at("projects").at(0).at("items").at(0);
	LAPILLI_CHECK_EQ(item.at("title"), Json("受け口の追加"));
	LAPILLI_CHECK_EQ(item.at("siteName"), Json("PC site-a"));
	LAPILLI_CHECK_EQ(item.at("ownerUserId"), Json("user-a"));
	LAPILLI_CHECK_EQ(f.get("/v1/work/repos", InboundSites::user("user-b")).body.at("repos").at(0).at("sessions").size(), std::size_t{1});
	const auto anonymous = f.get("/v1/nexus/work?scope=org", {}).body;
	LAPILLI_CHECK_EQ(anonymous.at("details"), Json(false));
	LAPILLI_CHECK(!anonymous.at("projects").at(0).contains("items"));
}

LAPILLI_TEST("再送・古い報告・complete: 同じ物は増えず、古い版は捨て、一覧に無い開いた作業は外す") {
	Fixture f;
	const Json both = Json::array({f.work("w-1", "一", "active", {{"revision", 2}}), f.work("w-2", "二", "active")});
	LAPILLI_CHECK_EQ(f.send("site-a", both).body, (Json{{"ok", true}, {"accepted", 2}, {"ignored", 0}, {"removed", 0}}));
	LAPILLI_CHECK_EQ(f.send("site-a", both).body, (Json{{"ok", true}, {"accepted", 2}, {"ignored", 0}, {"removed", 0}}));
	LAPILLI_CHECK_EQ(f.get("/v1/nexus/work", InboundSites::user("user-a")).body.at("items").size(), std::size_t{2});
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array({f.work("w-1", "古い題", "waiting")}), false).body.at("ignored"), Json(1));
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array({f.work("w-2", "二", "done", {{"revision", 2}})}), false).body.at("removed"), Json(0));
	//よその拠点の complete は自分の作業に触らない
	LAPILLI_CHECK_EQ(f.send("site-b", Json::array()).body.at("removed"), Json(0));
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array()).body.at("removed"), Json(1));	//w-1 だけ。終わった w-2 は残る
	const auto items = f.get("/v1/nexus/work", InboundSites::user("user-a")).body.at("items");
	LAPILLI_CHECK_EQ(items.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(items.at(0).at("workId"), Json("w-2"));
	LAPILLI_CHECK_EQ(f.store.forget("site-a"), std::int64_t{1});
}

LAPILLI_TEST("途絶えた作業は unknown、同じ版を送り直せば戻る。保存期間を過ぎれば消える") {
	Fixture f;
	const Json items = Json::array({f.work("w-1", "一", "active"), f.work("w-2", "二", "done")});
	f.send("site-a", items);
	const auto state = [&](std::size_t at) { return f.get("/v1/nexus/work", InboundSites::user("user-a")).body.at("items").at(at).at("state").get<std::string>(); };
	f.net.now += 15LL * 60 * 1000 + 1;
	LAPILLI_CHECK_EQ(state(0), std::string("unknown"));
	LAPILLI_CHECK_EQ(state(1), std::string("done"));
	f.send("site-a", items);
	LAPILLI_CHECK_EQ(state(0), std::string("active"));
	f.net.now += 14LL * 24 * 60 * 60 * 1000 + 1;
	LAPILLI_CHECK_EQ(f.get("/v1/nexus/work", InboundSites::user("user-a")).body.at("items"), Json::array());
	LAPILLI_CHECK_EQ(f.store.sweep(f.net.now), std::int64_t{2});
}

LAPILLI_TEST("受けない物: 知らない鍵・長い題・複数行の題・鍵の形・件数と大きさの上限") {
	Fixture f;
	const auto detail = [&](const Json& more) { return f.send("site-a", Json::array({f.work("ok", "一", "active"), f.work("bad", "二", "active", more)})).detail(); };
	for (const char* key : {"prompt", "summary", "branch", "path", "host", "transcript"}) LAPILLI_CHECK_EQ(detail({{key, "x"}}), std::string("body.items[1].") + key + ": unknown key");
	std::string eighty;
	for (int i = 0; i < 80; ++i) eighty += "あ";
	LAPILLI_CHECK_EQ(detail({{"title", eighty}}), std::string());
	LAPILLI_CHECK_EQ(detail({{"title", eighty + "い"}}), std::string("body.items[1].title: must be 1..80 characters"));
	LAPILLI_CHECK_EQ(detail({{"title", " "}}), std::string("body.items[1].title: must be 1..80 characters"));
	LAPILLI_CHECK_EQ(detail({{"title", "一\n二"}}), std::string("body.items[1].title: must be one line"));
	LAPILLI_CHECK_EQ(detail({{"title", "鍵 sk-a1b2c3d4e5f6g7h8i9"}}), std::string("body.items[1].title: looks like a credential (API key)"));
	LAPILLI_CHECK_EQ(detail({{"state", "running"}}), std::string("body.items[1].state: unexpected value"));
	LAPILLI_CHECK_EQ(detail({{"workId", "ok"}}), std::string("body.items[1].workId: duplicated"));
	LAPILLI_CHECK_EQ(detail({{"startedAt", shared::format_iso_ms(f.net.now)}}), std::string("body.items[1].startedAt: must not be after updatedAt"));
	Json many = Json::array();
	for (int i = 0; i < 201; ++i) many.push_back(f.work("m-" + std::to_string(i), "一", "active"));
	LAPILLI_CHECK_EQ(f.send("site-a", many).detail(), std::string("body.items: at most 200 items"));
	const auto big = f.net.signed_request("site-a", "POST", "/v1/nexus/work", std::string(256 * 1024 + 1, ' '));
	LAPILLI_CHECK_EQ(answer_of(http::handle_work(f.deps, big, {})).detail(), std::string("body: too large"));
}

LAPILLI_TEST("旗と守り: 切なら受けず読める。名乗りの無い公開側と外の接続元には件数も見せない") {
	Fixture f;
	f.send("site-a", Json::array({f.work("w-1", "一", "active")}));
	f.deps.enabled = false;
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array()).error(), std::string("nexus_work_disabled"));
	LAPILLI_CHECK_EQ(f.get("/v1/nexus/work", InboundSites::user("user-a")).body.at("items").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(answer_of(http::handle_work(f.deps, InboundSites::request("POST", "/v1/nexus/work", "{}"), {})).status, 401);
	auto outside = InboundSites::request("GET", "/v1/nexus/work?scope=org");
	outside.remote_address = "100.64.0.9";
	LAPILLI_CHECK_EQ(answer_of(http::handle_work(f.deps, outside, {})).status, 403);
	http::RequestContext tunnel;
	tunnel.public_side = true;
	LAPILLI_CHECK_EQ(f.get("/v1/work/repos", tunnel).status, 403);
	LAPILLI_CHECK_EQ(answer_of(http::handle_work(f.deps, InboundSites::request("DELETE", "/v1/work/repos"), {})).status, 405);
	LAPILLI_CHECK(!http::handle_work(f.deps, InboundSites::request("GET", "/v1/work/conversations"), {}));
	const auto options = app::read_nexus_inbound_options(env_of(Json::object()));
	LAPILLI_CHECK(!options.work);
	LAPILLI_CHECK(!options.work_org_details);
	LAPILLI_CHECK_EQ(options.work_days, std::int64_t{14});
}
