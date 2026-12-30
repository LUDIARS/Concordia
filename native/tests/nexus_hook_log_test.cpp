// Domain: nexus-intake
// 各自の Nexus から受けたフックの記録 (計画の決定 71)。
//   画面が読む形は native/parity/fixtures/hook_log.json (native/parity/tools/hook_log.mjs で TS 版を動かした物) と照らす。
//   受ける形の検査・再送・見せる範囲・保存期間はここで確かめる。
#include "app/nexus_inbound.hpp"
#include "http/hook_log_routes.hpp"
#include "nexus/secret_shapes.hpp"
#include "nexus_inbound_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;

namespace {

struct Fixture {
	Json data = load_fixture("hook_log.json");
	InboundSites net{data.at("now").get<std::int64_t>()};
	nexus::HookLogStore store{net.files.open(), 30};
	http::HookLogRouteDeps deps{&net.sites, &store, true, net.owners, [this] { return net.now; }};

	Answer send(const std::string& site, const Json& events) {
		const auto body = Json{{"schemaVersion", 1}, {"events", events}}.dump();
		return answer_of(http::handle_hook_log(deps, net.signed_request(site, "POST", "/v1/nexus/hooks", body), {}));
	}
	Answer audit(const http::RequestContext& who, const std::string& query = "") {
		return answer_of(http::handle_hook_log(deps, InboundSites::request("GET", "/v1/harness/audit" + query), who));
	}
	[[nodiscard]] Json event(const std::string& id, const Json& more = Json::object()) const {
		Json out{{"eventId", id}, {"runId", "run-1"}, {"hook", "gate"}, {"event", "gate"}, {"decision", "allow"}, {"occurredAt", shared::format_iso_ms(net.now - 60000)}};
		out.update(more);
		return out;
	}
};

} // namespace

LAPILLI_TEST("画面の口: 絞り込み・件数・並び・行の鍵は TS 版と同じ") {
	Fixture f;
	LAPILLI_CHECK_EQ(f.send("site-a", f.data.at("events")).body, (Json{{"ok", true}, {"accepted", f.data.at("events").size()}, {"ignored", 0}}));
	for (const auto& call : f.data.at("calls")) {
		const auto query = call.at("query").get<std::string>();
		auto got = f.audit(InboundSites::admin(), query);
		LAPILLI_CHECK_EQ(got.status, call.at("status").get<int>());
		for (auto& row : got.body.at("audit")) {
			LAPILLI_CHECK_EQ(row.at("site_id"), Json("site-a"));	//C++ 版で足した鍵
			row.erase("site_id");
		}
		LAPILLI_CHECK(same(got.body, call.at("body"), query));
	}
}

LAPILLI_TEST("再送: 同じ eventId は 1 度だけ残る。別の拠点の同じ ID は別の行") {
	Fixture f;
	const Json events = Json::array({f.event("e-1"), f.event("e-2")});
	LAPILLI_CHECK_EQ(f.send("site-a", events).body.at("accepted"), Json(2));
	LAPILLI_CHECK_EQ(f.send("site-a", events).body, (Json{{"ok", true}, {"accepted", 0}, {"ignored", 2}}));
	LAPILLI_CHECK_EQ(f.send("site-b", Json::array({f.event("e-1")})).body.at("accepted"), Json(1));
	LAPILLI_CHECK_EQ(f.audit(InboundSites::admin()).body.at("audit").size(), std::size_t{3});
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array()).body.at("accepted"), Json(0));
}

LAPILLI_TEST("見えるのは管理者と持ち主だけ: 件数の集計も自分の分だけ、それ以外の人には空") {
	Fixture f;
	f.send("site-a", Json::array({f.event("a-1"), f.event("a-2", {{"decision", "deny"}})}));
	f.send("site-b", Json::array({f.event("b-1")}));
	f.send("site-c", Json::array({f.event("c-1")}));
	LAPILLI_CHECK_EQ(f.audit(InboundSites::admin()).body.at("audit").size(), std::size_t{4});
	const auto own = f.audit(InboundSites::user("user-a")).body;
	LAPILLI_CHECK_EQ(own.at("audit").size(), std::size_t{2});
	for (const auto& row : own.at("audit")) LAPILLI_CHECK_EQ(row.at("site_id"), Json("site-a"));
	LAPILLI_CHECK_EQ(own.at("summary"), (Json::array({Json{{"decision", "allow"}, {"count", 1}}, Json{{"decision", "deny"}, {"count", 1}}})));
	const Json nothing{{"audit", Json::array()}, {"summary", Json::array()}};
	LAPILLI_CHECK_EQ(f.audit(InboundSites::user("user-c")).body, nothing);
	LAPILLI_CHECK_EQ(f.audit({}).body, nothing);	//管理トークンの無い手元の画面
	LAPILLI_CHECK_EQ(f.audit(InboundSites::user("nexus-site:site-c")).body, nothing);
}

LAPILLI_TEST("受けない物: 知らない鍵・文や道の入った名前・鍵の形・先の時刻・大きすぎる本文。1 件でも誤りなら 1 件も残さない") {
	Fixture f;
	const auto rejected = [&](const Json& more, const std::string& where) {
		const auto got = f.send("site-a", Json::array({f.event("ok"), f.event("bad", more)}));
		const bool matched = got.status == 400 && got.error() == "invalid_body" && got.detail().find(where) != std::string::npos;
		if (!matched) std::cerr << "want " << where << " got " << got.status << " " << got.body.dump() << "\n";
		return matched;
	};
	for (const char* key : {"command", "action", "filePath", "prompt", "cwd", "reason", "host"}) LAPILLI_CHECK(rejected({{key, "x"}}, std::string("body.events[1].") + key + ": unknown key"));
	LAPILLI_CHECK(rejected({{"tool", "rm -rf build"}}, "tool: only a name"));
	LAPILLI_CHECK(rejected({{"tool", "/home/me/secret.txt"}}, "tool: only a name"));
	LAPILLI_CHECK(rejected({{"hook", "9lives"}}, "hook: only a name"));
	LAPILLI_CHECK(rejected({{"reasonCode", "main へ直接 push した"}}, "reasonCode: only a lowercase word"));
	LAPILLI_CHECK(rejected({{"reasonCode", "No-Main-Push"}}, "reasonCode: only a lowercase word"));
	LAPILLI_CHECK(rejected({{"reasonCode", "sk-a1b2c3d4e5f6g7h8i9"}}, "reasonCode: looks like a credential"));
	LAPILLI_CHECK(rejected({{"decision", "ask"}}, "decision: unexpected value"));
	LAPILLI_CHECK(rejected({{"projectKey", "a\nb"}}, "projectKey: must be one line"));
	LAPILLI_CHECK(rejected({{"occurredAt", shared::format_iso_ms(f.net.now + 3600001)}}, "occurredAt: out of range"));
	LAPILLI_CHECK(rejected({{"eventId", "ok"}}, "eventId: duplicated"));
	//断る理由に値は入れない
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array({f.event("x", {{"tool", "cat hunter2"}})})).detail().find("hunter2"), std::string::npos);
	Json many = Json::array();
	for (int i = 0; i < 501; ++i) many.push_back(f.event("m-" + std::to_string(i)));
	LAPILLI_CHECK_EQ(f.send("site-a", many).detail(), std::string("body.events: at most 500 items"));
	auto big = f.net.signed_request("site-a", "POST", "/v1/nexus/hooks", std::string(256 * 1024 + 1, ' '));
	LAPILLI_CHECK_EQ(answer_of(http::handle_hook_log(f.deps, big, {})).detail(), std::string("body: too large"));
	LAPILLI_CHECK_EQ(f.audit(InboundSites::admin()).body.at("audit").size(), std::size_t{0});
}

LAPILLI_TEST("名乗りと旗: 公開側・外の接続元・違うトークンは断り、旗が切でも読める") {
	Fixture f;
	const auto body = Json{{"schemaVersion", 1}, {"events", Json::array({f.event("e-1")})}}.dump();
	const auto post = [&](const lapilli::http::ServerRequest& request, const http::RequestContext& context = {}) { return answer_of(http::handle_hook_log(f.deps, request, context)); };
	auto request = f.net.signed_request("site-a", "POST", "/v1/nexus/hooks", body);
	http::RequestContext outside;
	outside.public_side = true;
	LAPILLI_CHECK_EQ(post(request, outside).error(), std::string("not_public"));
	request.remote_address = "203.0.113.9";
	LAPILLI_CHECK_EQ(post(request).error(), std::string("remote_not_allowed"));
	auto other = InboundSites::request("POST", "/v1/nexus/hooks", body);
	LAPILLI_CHECK_EQ(post(other).status, 401);
	other.headers = {{"x-concordia-site-id", "site-a"}, {"authorization", "Bearer " + f.net.tokens.at("site-b")}};
	LAPILLI_CHECK_EQ(post(other).status, 401);
	f.send("site-a", Json::array({f.event("e-0")}));
	f.deps.enabled = false;
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array({f.event("e-1")})).error(), std::string("nexus_hook_log_disabled"));
	LAPILLI_CHECK_EQ(f.audit(InboundSites::admin()).body.at("audit").size(), std::size_t{1});
	f.deps.store = nullptr;
	LAPILLI_CHECK_EQ(f.audit(InboundSites::admin()).status, 503);
	LAPILLI_CHECK_EQ(answer_of(http::handle_hook_log(f.deps, InboundSites::request("DELETE", "/v1/nexus/hooks"), {})).status, 405);
	LAPILLI_CHECK(!http::handle_hook_log(f.deps, InboundSites::request("POST", "/v1/harness/gate"), {}));	//判定は受けない
}

LAPILLI_TEST("保存期間: 過ぎた物は受けず、見せず、掃除で消える") {
	Fixture f;
	constexpr std::int64_t kDay = 24LL * 60 * 60 * 1000;
	const auto old = Json::array({f.event("old", {{"occurredAt", shared::format_iso_ms(f.net.now - 31 * kDay)}}), f.event("edge", {{"occurredAt", shared::format_iso_ms(f.net.now - 30 * kDay)}}), f.event("new")});
	LAPILLI_CHECK_EQ(f.send("site-a", old).body, (Json{{"ok", true}, {"accepted", 2}, {"ignored", 1}}));
	f.net.now += 1;
	const auto view = f.audit(InboundSites::admin()).body;
	LAPILLI_CHECK_EQ(view.at("audit").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(view.at("summary"), (Json::array({Json{{"decision", "allow"}, {"count", 1}}})));
	LAPILLI_CHECK_EQ(f.store.sweep(f.net.now), std::int64_t{1});
	LAPILLI_CHECK_EQ(f.store.sweep(f.net.now), std::int64_t{0});
	LAPILLI_CHECK_EQ(f.store.sweep(f.net.now + 31 * kDay), std::int64_t{1});
}

LAPILLI_TEST("設定: 既定は切で 30 日。旗だけで DB が無い・日数の誤りは起動しない") {
	const auto defaults = app::read_nexus_inbound_options(env_of(Json::object()));
	LAPILLI_CHECK(!defaults.hook_log);
	LAPILLI_CHECK_EQ(defaults.hook_log_days, std::int64_t{30});
	const auto set = app::read_nexus_inbound_options(env_of({{"CONCORDIA_NEXUS_HOOK_LOG", "1"}, {"CONCORDIA_NEXUS_HOOK_LOG_RETENTION_DAYS", "7"}}));
	LAPILLI_CHECK(set.hook_log);
	LAPILLI_CHECK_EQ(set.hook_log_days, std::int64_t{7});
	const auto throws = [](auto run) {
		try {
			run();
			return false;
		} catch (const std::exception&) {
			return true;
		}
	};
	for (const char* bad : {"0", "-1", "3651", "7d", "1.5"}) LAPILLI_CHECK(throws([&] { app::read_nexus_inbound_options(env_of({{"CONCORDIA_NEXUS_HOOK_LOG_RETENTION_DAYS", bad}})); }));
	LAPILLI_CHECK(throws([&] { app::NexusInbound(set, {}, [](const std::string&) {}); }));
}

LAPILLI_TEST("明らかな鍵の形だけを見つけ、書き方の例は通す") {
	const std::string digits = "a1b2c3d4e5f6a7b8c9d0e1f2";
	for (const std::string& text : {"sk-" + digits, "x ghp_" + digits + " y", "AKIA" + std::string("ABCDEFGH12345678"), std::string("-----BEGIN RSA PRIVATE KEY-----"), "Authorization: Bearer " + digits,
			 "api_key: \"" + digits + "\"", "PASSWORD=" + digits, std::string("https://name:pw@example.com/x"), "eyJhbGciOiJ." + digits + "." + digits,
			 "https://discord.com/api/webhooks/123456789012345678/" + digits}) {
		LAPILLI_CHECK(nexus::find_secret_shape(text).has_value());
	}
	for (const char* text : {"token は env CONCORDIA_ADMIN_TOKEN から読む", "`x-concordia-admin-token: <トークン>`", "sk-learn-something-very-long-name", "https://user:<password>@example.com", "password: ********",
			 "secret = take_secret_env(name)", "Bearer <トークン>", "task-risk-a1b2c3d4e5f6a7b8c9", "https://example.com/a@b:c"}) {
		const auto found = nexus::find_secret_shape(text);
		if (found) std::cerr << text << ": " << *found << "\n";
		LAPILLI_CHECK(!found);
	}
}
