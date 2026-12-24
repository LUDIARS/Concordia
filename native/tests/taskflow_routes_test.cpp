// Domain: taskflow
// P7c の HTTP の口 (TS 版 src/api/taskflow-triage.ts・taskflow-confirmations.ts の場合と、C++ 版で足した棚卸しのカードへの答え)。
// 口の答えは Node 版が偽の runtime で書き出した期待値 (native/parity/fixtures/taskflow.json の routes) と突き合わせる。
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"
#include "http/routes.hpp"
#include "http/taskflow_routes.hpp"
#include "shared/text.hpp"
#include "taskflow/repository.hpp"
#include "taskflow/runtime.hpp"

#include "taskflow_fixture.hpp"
#include "web_sso/policy.hpp"

#include <lapilli/test/check.hpp>

#include <cmath>

using namespace concordia;
using namespace concordia::http;
using namespace taskflow_fixture;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

//TS 版の偽の runtime と同じ答え。呼ばれた口と引数を覚える
struct FakeTriage {
	Json calls = Json::array();
	bool enabled = true;

	TaskflowTriageApi api() {
		TaskflowTriageApi out;
		out.read = [this](const std::optional<std::string>& date) -> std::optional<Json> {
			calls.push_back({{"fn", "read"}, {"args", Json::array({nullable(date)})}});
			if (date == std::optional<std::string>("2026-12-01")) return std::nullopt;
			return Json{{"date", date.value_or("2026-12-14")}, {"ok", true}};
		};
		out.run = [this]() -> std::optional<std::string> {
			calls.push_back({{"fn", "run"}, {"args", Json::array()}});
			return enabled ? std::optional<std::string>("2026-12-14") : std::nullopt;
		};
		out.checksheet = [this](const std::optional<std::string>& date) -> std::optional<Json> {
			calls.push_back({{"fn", "checksheet"}, {"args", Json::array({nullable(date)})}});
			if (date == std::optional<std::string>("2026-12-01")) return std::nullopt;
			return Json{{"date", date.value_or("2026-12-14")}};
		};
		out.confirmation_page = [this](const std::string& date, std::int64_t project, std::int64_t page) -> std::optional<Json> {
			calls.push_back({{"fn", "confirmationPage"}, {"args", Json::array({date, project, page})}});
			if (project == 9) return std::nullopt;
			return Json::array({Json{{"taskId", "t"}, {"page", page}}});
		};
		out.submit = [this](const std::string& date, std::int64_t project, const std::vector<taskflow::ConfirmationSelection>& selections,
						 const std::string& actor) -> std::optional<std::int64_t> {
			Json list = Json::array();
			for (const auto& s : selections) {
				list.push_back({{"taskId", s.task_id}, {"revision", s.revision}, {"action", taskflow::confirmation_action_name(s.action)}, {"note", s.note}});
			}
			calls.push_back({{"fn", "submitConfirmations"}, {"args", Json::array({date, project, list, actor})}});
			if (project == 9) return std::nullopt;
			return static_cast<std::int64_t>(selections.size()) - 1;
		};
		return out;
	}
};

ServerRequest request_of(const std::string& root, const Json& scenario, RequestContext& context) {
	ServerRequest request;
	request.method = scenario.at("method").get<std::string>();
	const auto target = scenario.at("target").get<std::string>();
	request.target = root + (target.rfind("/?", 0) == 0 ? target.substr(1) : target == "/" ? std::string() : target);
	const auto mark = request.target.find('?');
	request.path = request.target.substr(0, mark);
	request.query = mark == std::string::npos ? std::string() : request.target.substr(mark + 1);
	request.remote_address = "192.0.2.1";
	const Json headers = scenario.value("headers", Json::object());
	for (const auto& [name, value] : headers.items()) {
		if (name == "x-test-local") {
			if (value == "1") request.remote_address = "127.0.0.1";
			continue;
		}
		request.headers.emplace_back(name, value.get<std::string>());
	}
	if (scenario.contains("body")) request.body = scenario.at("body").get<std::string>();
	if (const auto vars = scenario.find("vars"); vars != scenario.end()) {
		const auto& identity = vars->at("concordiaWebIdentity");
		web_sso::EnterpriseSession session;
		session.user_id = identity.at("userId").get<std::string>();
		session.organization_id = identity.at("organizationId").get<std::string>();
		session.organization_role = identity.at("organizationRole").get<std::string>();
		context.web_identity = session;
		context.public_side = true;
		context.viewer.user_id = session.user_id;
		context.viewer.is_admin = web_sso::role_allowed(session.organization_role);
	}
	return request;
}

Json body_of(const ServerResponse& response) {
	const auto parsed = lapilli::json::try_parse(response.body);
	return parsed ? *parsed : Json(response.body);
}

Json cache_of(const ServerResponse& response) {
	const auto value = lapilli::http::header_value(response.headers, "cache-control");
	return value ? Json(*value) : Json(nullptr);
}

void check_routes(const char* section, const std::string& root) {
	for (const auto& scenario : fixture().at("routes").at(section)) {
		const auto& request_json = scenario.at("request");
		FakeTriage fake;
		fake.enabled = !request_json.value("disabled", false);
		TaskflowRouteDeps deps;
		deps.triage = fake.api();
		RequestContext context;
		const auto request = request_of(root, request_json, context);
		//C++ 版で棚卸しを始めるには管理トークンが要る
		if (request.path.ends_with("/run")) context.admin_actor = web_sso::AdminActor::Allowed;
		const auto response = handle_taskflow(deps, request, context);
		const std::string what = request_json.dump();
		LAPILLI_CHECK(response.has_value());
		if (!response) continue;
		LAPILLI_CHECK(same(Json(response->status), scenario.at("status"), what));
		LAPILLI_CHECK(same(body_of(*response), scenario.at("body"), what));
		LAPILLI_CHECK(same(cache_of(*response), scenario.at("cache"), what));
		LAPILLI_CHECK(same(fake.calls, scenario.at("calls"), what));
	}
}

ServerRequest plain_request(std::string method, std::string target, std::string body = {}, std::string remote = "127.0.0.1") {
	ServerRequest request;
	request.method = std::move(method);
	request.target = std::move(target);
	const auto mark = request.target.find('?');
	request.path = request.target.substr(0, mark);
	request.query = mark == std::string::npos ? std::string() : request.target.substr(mark + 1);
	request.body = std::move(body);
	request.remote_address = std::move(remote);
	request.headers.emplace_back("host", "localhost:4100");
	return request;
}

} // namespace

LAPILLI_TEST("parity: GET /v1/admin/taskflow-triage と POST /run (日付の形・記録の無い日・動かせない拠点)") {
	check_routes("triage", "/v1/admin/taskflow-triage");
}

LAPILLI_TEST("parity: /v1/admin/taskflow-confirmations (管理者・同じオリジン・数の読み替え・本文の形)") {
	check_routes("confirmations", "/v1/admin/taskflow-confirmations");
}

LAPILLI_TEST("Number() の読み替え (z.coerce.number)") {
	LAPILLI_CHECK(js_number("") == std::optional<double>(0));
	LAPILLI_CHECK(js_number(" 12 ") == std::optional<double>(12));
	LAPILLI_CHECK(js_number("0x1F") == std::optional<double>(31));
	LAPILLI_CHECK(js_number("0b101") == std::optional<double>(5));
	LAPILLI_CHECK(js_number("0o17") == std::optional<double>(15));
	LAPILLI_CHECK(js_number("1e3") == std::optional<double>(1000));
	LAPILLI_CHECK(js_number(".5") == std::optional<double>(0.5));
	LAPILLI_CHECK(js_number("5.") == std::optional<double>(5));
	LAPILLI_CHECK(js_number("-0x10") == std::nullopt);
	LAPILLI_CHECK(js_number("1e") == std::nullopt);
	LAPILLI_CHECK(js_number("abc") == std::nullopt);
	LAPILLI_CHECK(js_number("inf") == std::nullopt);
	LAPILLI_CHECK(js_number("Infinity") == std::optional<double>(HUGE_VAL));
	LAPILLI_CHECK(js_number("1_000") == std::nullopt);
}

LAPILLI_TEST("確認チェックシートのローカルの管理者は localhost 宛ての loopback だけ (転送・トンネル・公開側は断る)") {
	RequestContext context;
	auto request = plain_request("GET", "/v1/admin/taskflow-confirmations");
	LAPILLI_CHECK(is_local_admin(request, context));
	auto other_host = request;
	other_host.headers = {{"host", "cc.example.com"}};
	LAPILLI_CHECK(!is_local_admin(other_host, context));
	auto forwarded = request;
	forwarded.headers.emplace_back("x-forwarded-for", "203.0.113.1");
	LAPILLI_CHECK(!is_local_admin(forwarded, context));
	auto tunnel = request;
	tunnel.headers.emplace_back("cf-connecting-ip", "203.0.113.1");
	LAPILLI_CHECK(!is_local_admin(tunnel, context));
	auto remote = plain_request("GET", "/v1/admin/taskflow-confirmations", {}, "192.0.2.1");
	LAPILLI_CHECK(!is_local_admin(remote, context));
	RequestContext public_side;
	public_side.public_side = true;
	LAPILLI_CHECK(!is_local_admin(request, public_side));
	auto v6 = request;
	v6.headers = {{"host", "[::1]:4100"}};
	v6.remote_address = "::1";
	LAPILLI_CHECK(is_local_admin(v6, context));
	auto bad_port = request;
	bad_port.headers = {{"host", "localhost:x"}};
	LAPILLI_CHECK(!is_local_admin(bad_port, context));
}

LAPILLI_TEST("棚卸しが動かない拠点: 読み取りは 404、実行は 409、チェックシートは null、書き込みは 409") {
	TaskflowRouteDeps deps;	//既定は runtime 無しの口
	RequestContext context;
	auto get = plain_request("GET", "/v1/admin/taskflow-triage");
	LAPILLI_CHECK_EQ(handle_taskflow(deps, get, context)->status, 404);
	auto run = plain_request("POST", "/v1/admin/taskflow-triage/run");
	RequestContext manager;
	manager.admin_actor = web_sso::AdminActor::Allowed;
	LAPILLI_CHECK_EQ(handle_taskflow(deps, run, manager)->status, 409);
	auto sheet = plain_request("GET", "/v1/admin/taskflow-confirmations");
	const auto sheet_response = handle_taskflow(deps, sheet, context);
	LAPILLI_CHECK_EQ(sheet_response->status, 200);
	LAPILLI_CHECK_EQ(sheet_response->body, std::string("{\"sheet\":null}"));
	auto page = plain_request("GET", "/v1/admin/taskflow-confirmations/2026-12-14/projects/1");
	LAPILLI_CHECK_EQ(handle_taskflow(deps, page, context)->status, 404);
	auto submit = plain_request("POST", "/v1/admin/taskflow-confirmations/2026-12-14/projects/1",
		R"({"selections":[{"taskId":"t","revision":")" + std::string(64, 'a') + R"(","action":"confirmed","note":""}]})");
	submit.headers.emplace_back("content-type", "application/json");
	submit.headers.emplace_back("sec-fetch-site", "same-origin");
	submit.headers.emplace_back("origin", "http://localhost:4100");
	LAPILLI_CHECK_EQ(handle_taskflow(deps, submit, context)->status, 409);
	auto large = submit;
	large.body = std::string(128 * 1024 + 1, ' ');
	LAPILLI_CHECK_EQ(handle_taskflow(deps, large, context)->status, 413);
	//一覧は本体が無ければ 503、形の違う問い合わせは先に 400
	LAPILLI_CHECK_EQ(handle_taskflow(deps, plain_request("GET", "/v1/taskflow/overview"), context)->status, 503);
	LAPILLI_CHECK_EQ(handle_taskflow(deps, plain_request("GET", "/v1/taskflow/overview?status=x"), context)->status, 400);
	//他の口には答えない
	LAPILLI_CHECK(!handle_taskflow(deps, plain_request("GET", "/v1/taskflow/tasks"), context));
}

LAPILLI_TEST("一覧の失敗は TS 版の onError と同じ形 (no-store)") {
	TaskflowRouteDeps deps;
	deps.overview = [](const taskflow::OverviewQuery&) -> Json { throw actio::ActioError("Actio task project binding missing or ambiguous"); };
	RequestContext context;
	const auto response = handle_taskflow(deps, plain_request("GET", "/v1/taskflow/overview?project=x"), context);
	const auto expected = actio::describe_failure("Actio task project binding missing or ambiguous");
	LAPILLI_CHECK_EQ(response->status, expected.status);
	LAPILLI_CHECK(same(body_of(*response), Json{{"error", "taskflow_actio_unavailable_or_invalid_scope"}, {"reason", expected.code}}));
	LAPILLI_CHECK(same(cache_of(*response), Json("no-store")));
	deps.overview = [](const taskflow::OverviewQuery& query) -> Json { return Json{{"project", query.project.value_or("")}}; };
	const auto ok = handle_taskflow(deps, plain_request("GET", "/v1/taskflow/overview?project=%20P1%20"), context);
	LAPILLI_CHECK_EQ(ok->status, 200);
	LAPILLI_CHECK_EQ(ok->body, std::string("{\"project\":\"p1\"}"));
}

LAPILLI_TEST("棚卸しのカードへの答え: 管理者・loopback だけ、選択肢だけ、他のカードは Nexus の口へ") {
	const auto& scenario = fixture().at("flow");
	lapilli::sqlite::OpenOptions open;
	open.create = true;
	auto triage_db = lapilli::sqlite::Database::open(":memory:", open);
	taskflow::ensure_triage_schema(triage_db);
	taskflow::TriageRepository repository(std::move(triage_db));
	auto card_db = lapilli::sqlite::Database::open(":memory:", open);
	control_cards::ensure_schema(card_db);
	control_cards::ControlCardRepository cards(std::move(card_db));
	FakeActio fake(scenario.at("tasks"));
	actio::WorkflowClient workflow(fake.request());
	const auto bindings = actio_fixture::bindings_of(scenario.at("bindings"));
	taskflow::TriageRuntimeOptions options;
	options.repository = &repository;
	options.bindings = [&bindings] { return bindings; };
	options.client.list = [&workflow](const actio::Binding& b, const std::function<void()>& check) { return workflow.list_for_triage(b, check); };
	options.client.cancel = [&workflow](const actio::Binding& b, const taskflow::TriageCancellation& p, const std::string& m) {
		return workflow.cancel_triaged_task(b, p, m);
	};
	options.client.record = [&workflow](const actio::Binding& b, const taskflow::TriageTarget& t, const taskflow::ConfirmationDecision& d,
								const std::function<bool()>& owns) { return workflow.record_confirmation(b, t, d, owns); };
	options.enabled = true;
	const auto now = scenario.at("now").get<std::int64_t>();
	options.now = [now] { return now; };
	options.new_id = [] { return shared::random_uuid(); };
	options.cards = &cards;
	taskflow::TriageRuntime runtime(std::move(options));
	runtime.run();
	runtime.wait_scan();
	runtime.reconcile_cards();
	const auto open_cards = cards.list_open_by_kind_prefix("actio-triage:");
	LAPILLI_CHECK_EQ(open_cards.size(), std::size_t{2});
	control_cards::CardSourceItem other;
	other.source_kind = "nexus:site-1";
	other.source_key = "q-1";
	other.summary = "他の拠点の質問";
	other.raised_at = now;
	const auto other_card = cards.open("other-card", other, now);

	RouteDeps route_deps;
	route_deps.taskflow.cards = &cards;
	route_deps.taskflow.runtime = &runtime;
	route_deps.taskflow.triage = triage_api(&runtime);
	Routes routes(std::move(route_deps));
	const auto answer = [&](const std::string& id, const std::string& body, const std::string& remote, const RequestContext& context) {
		auto request = plain_request("POST", "/v1/control/cards/" + id + "/answer", body, remote);
		request.headers.emplace_back("content-type", "application/json");
		return routes.handle(request, context);
	};
	RequestContext local;	//手元で、管理トークンを付けた人
	local.admin_actor = web_sso::AdminActor::Allowed;
	local.viewer.is_admin = true;
	RequestContext tokenless;
	tokenless.admin_actor = web_sso::AdminActor::Missing;
	RequestContext stranger;
	stranger.public_side = true;
	stranger.viewer.user_id = "user-9";
	const auto& card = open_cards.front();
	LAPILLI_CHECK_EQ(answer(card.id, R"({"answer":"保留する"})", "192.0.2.1", stranger).status, 403);
	LAPILLI_CHECK_EQ(answer(card.id, R"({"answer":"保留する"})", "127.0.0.1", tokenless).status, 401);
	LAPILLI_CHECK_EQ(routes.handle(plain_request("POST", "/v1/admin/taskflow-triage/run"), tokenless).status, 401);
	LAPILLI_CHECK_EQ(answer(card.id, R"({"answer":"はい"})", "127.0.0.1", local).status, 400);
	LAPILLI_CHECK_EQ(answer(card.id, R"({"other":1})", "127.0.0.1", local).status, 400);
	RequestContext admin;
	admin.public_side = true;
	web_sso::EnterpriseSession session;
	session.user_id = "user-1";
	session.organization_id = "org-1";
	session.organization_role = "admin";
	admin.web_identity = session;
	admin.viewer.user_id = "user-1";
	admin.viewer.is_admin = true;
	const auto decided = answer(card.id, R"({"answer":" 保留する "})", "192.0.2.1", admin);
	LAPILLI_CHECK_EQ(decided.status, 200);
	LAPILLI_CHECK(same(body_of(decided), Json{{"ok", true}, {"answer_text", "保留する"}}));
	const auto stored = repository.proposal(card.source_key);
	LAPILLI_CHECK(stored && stored->decision == "held" && stored->actor == std::optional<std::string>("web:org-1:user-1"));
	LAPILLI_CHECK_EQ(answer(card.id, R"({"answer":"保留する"})", "127.0.0.1", local).status, 409);
	//他のカードは Nexus の口 (その拠点の持ち主だけ) が答える
	const auto nexus = answer(other_card.id, R"({"answer":"はい"})", "127.0.0.1", local);
	LAPILLI_CHECK(nexus.status != 200);
	LAPILLI_CHECK(nexus.body.find("質問が見つかりません") == std::string::npos);
	runtime.stop();
}
