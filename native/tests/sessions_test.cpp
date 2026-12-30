// Lictor の会話状況リレーの受け口 (sessions)。契約は Lictor cpp/src/concordia.cpp と
// Lictor/spec/interface/concordia-client.md。登録 → patch / working-targets → event /
// transcript-frame / stat → pending-tasks / discord-channels / conflicts → 終了。
#include "http/session_routes.hpp"
#include "sessions/repository.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <memory>
#include <string>

using namespace concordia;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

struct Fixture {
	std::int64_t now_ms = 1'767'225'600'000;	//2026-01-01T00:00:00Z
	std::unique_ptr<sessions::SessionRepository> repo;
	http::SessionRouteDeps deps;

	Fixture() {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		auto db = Database::open(":memory:", options);
		sessions::ensure_session_schema(db);
		repo = std::make_unique<sessions::SessionRepository>(std::move(db));
		deps.repo = repo.get();
		deps.now_ms = [this] { return now_ms; };
	}

	lapilli::http::ServerResponse call(const std::string& method, const std::string& path, const std::string& body = {},
		const std::string& query = {}) {
		lapilli::http::ServerRequest r;
		r.method = method;
		r.path = path;
		r.query = query;
		r.body = body;
		r.remote_address = "127.0.0.1";
		if (!body.empty()) r.headers.push_back({"content-type", "application/json"});
		http::RequestContext local;
		local.admin_actor = web_sso::AdminActor::Allowed;
		const auto response = http::handle_sessions(deps, r, local);
		LAPILLI_CHECK(response.has_value());
		return *response;
	}

	lapilli::http::ServerResponse register_session(const std::string& id = "lictor-11111111-2222-3333-4444-555555555555") {
		return call("POST", "/v1/sessions",
			R"({"id":")" + id +
				R"(","provider":"claude-code","repo_path":"/repo/Concordia","repo_origin":"LUDIARS/Concordia","host":"vm","branch":"main","metadata":{"lictor_pid":123,"wrapped_by":"lictor"}})");
	}
};

Json body_json(const lapilli::http::ServerResponse& response) {
	return lapilli::json::parse(response.body);
}

const std::string kId = "lictor-11111111-2222-3333-4444-555555555555";

} // namespace

LAPILLI_TEST("sessions: register, patch, working-targets, event, transcript, stat, end") {
	Fixture f;
	const auto registered = f.register_session();
	LAPILLI_CHECK_EQ(registered.status, 200);
	const auto session = body_json(registered).at("session");
	LAPILLI_CHECK_EQ(session.at("id").get<std::string>(), kId);
	LAPILLI_CHECK_EQ(session.at("status").get<std::string>(), std::string("active"));
	LAPILLI_CHECK_EQ(session.at("provider").get<std::string>(), std::string("claude-code"));
	LAPILLI_CHECK_EQ(session.at("started_at").get<std::int64_t>(), std::int64_t{1'767'225'600});

	//lictor_port の patch (metadata の浅いマージ)
	const auto patched = f.call("PATCH", "/v1/sessions/" + kId, R"({"metadata":{"lictor_port":4321}})");
	LAPILLI_CHECK_EQ(patched.status, 200);
	LAPILLI_CHECK_EQ(body_json(patched).at("ok").get<bool>(), true);
	auto detail = body_json(f.call("GET", "/v1/sessions/" + kId));
	LAPILLI_CHECK_EQ(detail.at("session").at("metadata").at("lictor_port").get<int>(), 4321);
	LAPILLI_CHECK_EQ(detail.at("session").at("metadata").at("wrapped_by").get<std::string>(), std::string("lictor"));

	//current_task の patch は task_update event も残す
	LAPILLI_CHECK_EQ(f.call("PATCH", "/v1/sessions/" + kId, R"({"current_task":"実装中","branch":"feat/x"})").status, 200);
	detail = body_json(f.call("GET", "/v1/sessions/" + kId));
	LAPILLI_CHECK_EQ(detail.at("session").at("current_task").get<std::string>(), std::string("実装中"));
	LAPILLI_CHECK_EQ(detail.at("session").at("branch").get<std::string>(), std::string("feat/x"));
	LAPILLI_CHECK_EQ(detail.at("counts").at("events").get<std::int64_t>(), std::int64_t{1});

	//working-targets の追加と読み戻し
	const auto targets = f.call("PATCH", "/v1/sessions/" + kId + "/working-targets",
		R"({"add":{"repo":"/repo/Lictor","branch":"main"}})");
	LAPILLI_CHECK_EQ(targets.status, 200);
	const auto registration = body_json(targets).at("registration");
	LAPILLI_CHECK_EQ(registration.at("working_targets").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(registration.at("working_targets")[0].at("repo").get<std::string>(), std::string("/repo/Lictor"));
	LAPILLI_CHECK_EQ(registration.at("working_targets")[0].at("source").get<std::string>(), std::string("explicit"));
	//相対パスは 400
	LAPILLI_CHECK_EQ(f.call("PATCH", "/v1/sessions/" + kId + "/working-targets",
		R"({"add":{"repo":"relative/path","branch":"main"}})").status, 400);

	//event
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/sessions/" + kId + "/event",
		R"({"kind":"prompt","payload":{"summary":"やって"}})").status, 200);
	//launch-stage も event として残る
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/sessions/" + kId + "/launch-stage",
		R"({"stage":"sidecar","status":"succeeded","result":{"port":4321}})").status, 200);

	//transcript-frame: 保存と (session_id, seq) 重複の冪等
	const auto frame = f.call("POST", "/v1/sessions/" + kId + "/transcript-frame",
		R"({"seq":0,"kind":"text","payload":{"role":"user","text":"hi"}})");
	LAPILLI_CHECK_EQ(frame.status, 200);
	LAPILLI_CHECK_EQ(body_json(frame).at("persisted").get<bool>(), true);
	const auto dup = f.call("POST", "/v1/sessions/" + kId + "/transcript-frame",
		R"({"seq":0,"kind":"text","payload":{"role":"user","text":"hi"}})");
	LAPILLI_CHECK_EQ(body_json(dup).at("persisted").get<bool>(), false);
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/sessions/" + kId + "/transcript-frame",
		R"({"seq":1,"kind":"text","payload":{"role":"assistant","text":"hello"}})").status, 200);

	//stat は保存のみ
	const auto stat = f.call("POST", "/v1/stat/" + kId, R"({"payload":{"note":"ok"}})");
	LAPILLI_CHECK_EQ(stat.status, 200);
	LAPILLI_CHECK_EQ(body_json(stat).at("ok").get<bool>(), true);

	//pending-tasks は空、discord-channels は 404 で再試行を止める
	const auto pending = f.call("GET", "/v1/sessions/" + kId + "/pending-tasks");
	LAPILLI_CHECK_EQ(pending.status, 200);
	LAPILLI_CHECK(body_json(pending).at("tasks").empty());
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/sessions/" + kId + "/discord-channels").status, 404);

	//一覧と詳細の件数
	const auto list = body_json(f.call("GET", "/v1/sessions"));
	LAPILLI_CHECK_EQ(list.at("sessions").size(), std::size_t{1});
	detail = body_json(f.call("GET", "/v1/sessions/" + kId));
	LAPILLI_CHECK_EQ(detail.at("counts").at("transcripts").get<std::int64_t>(), std::int64_t{2});
	LAPILLI_CHECK_EQ(detail.at("counts").at("stats").get<std::int64_t>(), std::int64_t{1});
	LAPILLI_CHECK(detail.at("counts").at("events").get<std::int64_t>() >= 3);
	LAPILLI_CHECK(!detail.at("events").empty());

	//終了と session-end-done
	const auto ended = f.call("DELETE", "/v1/sessions/" + kId);
	LAPILLI_CHECK_EQ(ended.status, 200);
	LAPILLI_CHECK_EQ(body_json(ended).at("session").at("status").get<std::string>(), std::string("ended"));
	LAPILLI_CHECK(body_json(ended).at("report").is_null());
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/sessions/" + kId + "/session-end-done", "{}").status, 200);
	//再登録で active に戻る
	LAPILLI_CHECK_EQ(f.register_session().status, 200);
	LAPILLI_CHECK_EQ(body_json(f.call("GET", "/v1/sessions/" + kId)).at("session").at("status").get<std::string>(),
		std::string("active"));
}

LAPILLI_TEST("sessions: unknown session and validation") {
	Fixture f;
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/sessions/nope").status, 404);
	LAPILLI_CHECK_EQ(f.call("PATCH", "/v1/sessions/nope", "{}").status, 404);
	LAPILLI_CHECK_EQ(f.call("DELETE", "/v1/sessions/nope").status, 404);
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/sessions/nope/event", R"({"kind":"prompt"})").status, 404);
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/sessions/nope/transcript-frame", R"({"seq":0,"kind":"text","payload":{}})").status, 404);
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/sessions/nope/pending-tasks").status, 404);
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/stat/nope", R"({"payload":{}})").status, 404);
	//登録の必須項目と provider
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/sessions", R"({"id":"x"})").status, 400);
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/sessions",
		R"({"id":"x","provider":"nope","repo_path":"/r","host":"h"})").status, 400);
	//repo が無ければ生やさない
	http::SessionRouteDeps off;
	lapilli::http::ServerRequest r;
	r.method = "GET";
	r.path = "/v1/sessions";
	LAPILLI_CHECK(!http::handle_sessions(off, r, http::RequestContext{}).has_value());
}

LAPILLI_TEST("sessions: monitor conflicts from registered sessions") {
	Fixture f;
	LAPILLI_CHECK_EQ(f.register_session().status, 200);
	LAPILLI_CHECK_EQ(f.register_session("lictor-aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee").status, 200);
	//自分を除くと、同じ (repo, branch) の相手が 1 件
	auto conflicts = body_json(f.call("GET", "/v1/monitor/conflicts", {},
		"repo=%2Frepo%2FConcordia&branch=main&exclude_session=" + kId));
	LAPILLI_CHECK_EQ(conflicts.at("conflicts").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(conflicts.at("conflicts")[0].at("id").get<std::string>(),
		std::string("lictor-aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee"));
	LAPILLI_CHECK_EQ(conflicts.at("branches").size(), std::size_t{1});
	//branch が違えば conflict には載らない (branches 集計には残る)
	conflicts = body_json(f.call("GET", "/v1/monitor/conflicts", {},
		"repo=%2Frepo%2FConcordia&branch=other&exclude_session=" + kId));
	LAPILLI_CHECK(conflicts.at("conflicts").empty());
	LAPILLI_CHECK_EQ(conflicts.at("branches").size(), std::size_t{1});
	//repo_origin でも引ける。repo が無ければ 400
	conflicts = body_json(f.call("GET", "/v1/monitor/conflicts", {},
		"repo=LUDIARS%2FConcordia&branch=main&exclude_session=" + kId));
	LAPILLI_CHECK_EQ(conflicts.at("conflicts").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/monitor/conflicts").status, 400);
	//終了したセッションは母集団から外れる
	LAPILLI_CHECK_EQ(f.call("DELETE", "/v1/sessions/lictor-aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee").status, 200);
	conflicts = body_json(f.call("GET", "/v1/monitor/conflicts", {},
		"repo=%2Frepo%2FConcordia&branch=main&exclude_session=" + kId));
	LAPILLI_CHECK(conflicts.at("conflicts").empty());
}

LAPILLI_TEST("sessions: local operator only, stable identity and no enrollment disclosure") {
	Fixture f;
	lapilli::http::ServerRequest r;
	r.method = "GET";
	r.path = "/v1/sessions";
	r.remote_address = "127.0.0.1";
	LAPILLI_CHECK_EQ(http::handle_sessions(f.deps, r, {})->status, 403);
	http::RequestContext pub;
	pub.admin_actor = web_sso::AdminActor::Allowed;
	pub.public_side = true;
	LAPILLI_CHECK_EQ(http::handle_sessions(f.deps, r, pub)->status, 403);
	const auto reg = f.call("POST", r.path,
		R"({"id":"fixture","provider":"claude-code","repo_path":"/a","host":"vm","target_project":"a","metadata":{"concordia_spawn_id":"fixture-only"}})");
	LAPILLI_CHECK_EQ(reg.status, 200);
	LAPILLI_CHECK(reg.body.find("fixture-only") == std::string::npos);
	LAPILLI_CHECK_EQ(f.call("POST", r.path,
		R"({"id":"fixture","provider":"claude-code","repo_path":"/a","host":"vm","target_project":"b"})").status, 409);
	LAPILLI_CHECK_EQ(f.call("PATCH", r.path + "/fixture", R"({"target_project":null})").status, 409);
	LAPILLI_CHECK_EQ(f.call("PATCH", r.path + "/fixture", R"({"repo_path":"/b"})").status, 409);
	LAPILLI_CHECK_EQ(f.call("PATCH", r.path + "/fixture", R"({"metadata":{"concordia_spawn_id":null}})").status, 403);
	LAPILLI_CHECK(f.call("GET", r.path).body.find("fixture-only") == std::string::npos);
	LAPILLI_CHECK_EQ(f.repo->find("fixture")->target_project.value(), std::string("a"));
}

LAPILLI_TEST("scoped Lictor: active session, paired credential, exact project and event only") {
	Fixture f;
	f.call("POST", "/v1/sessions", R"({"id":"fixture","provider":"claude-code","repo_path":"/a","host":"vm","target_project":"a"})");
	lapilli::http::ServerRequest r;
	r.remote_address = "127.0.0.1";
	r.method = "POST";
	r.path = "/v1/sessions/fixture/event";
	r.body = R"({"kind":"prompt","payload":{"summary":"ok"}})";
	r.headers = {{"content-type","application/json"},{"x-concordia-session-id","fixture"}};
	http::RelayBinding g{http::RelayOp::event, "lictor", "a", "fixture", INT64_MAX};
	f.deps.verify_relay = [&](const auto& req) -> std::optional<http::RelayBinding> {
		if (req.header("x-concordia-session-secret") != "fixture") return {};
		return g;
	};
	auto call = [&] { return http::handle_sessions(f.deps, r, {})->status; };
	LAPILLI_CHECK_EQ(call(), 403);
	r.headers.emplace_back("x-concordia-session-secret","invalid");
	LAPILLI_CHECK_EQ(call(), 403);
	r.headers.back().second = "fixture";
	LAPILLI_CHECK_EQ(call(), 200);
	g.project = "b";
	LAPILLI_CHECK_EQ(call(), 403);
	g.project = "a";
	r.path = "/v1/sessions/other/event";
	LAPILLI_CHECK_EQ(call(), 403);
	r.path = "/v1/sessions/fixture/session-end-done";
	LAPILLI_CHECK_EQ(call(), 403);
	r.path = "/v1/sessions/fixture/event";
	f.call("DELETE", "/v1/sessions/fixture");
	LAPILLI_CHECK_EQ(call(), 403);
}
