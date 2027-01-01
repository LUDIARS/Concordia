// Domain: gen5-flow
// P7b: Gen5 の Actio の口・採用のジョブ・Conflux の口 (TS 版 gen5-flow/adapters/actio-tasks.ts・actio-task-writer.ts・
// application/adoption-job.ts・adapters/conflux-client.ts の場合を写す)。
// 純粋な部分は Node 版が書き出した期待値 (native/parity/fixtures/actio.json) と突き合わせ、
// 読み取りのやり直し・失敗の扱い・採用のジョブの冪等は本物の HTTP (偽の Actio・偽の Conflux) と一時の DB で見る。
#include "actio/transport.hpp"
#include "gen5/actio_tasks.hpp"
#include "gen5/adoption_job.hpp"
#include "gen5/conflux_client.hpp"
#include "gen5/driver_runtime.hpp"
#include "gen5/job_store.hpp"
#include "gen5/keys.hpp"
#include "gen5/steps.hpp"

#include "actio_fixture.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <filesystem>
#include <limits>

using namespace concordia;
using namespace concordia::gen5;
using namespace actio_fixture;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::sqlite::Database;
using lapilli::sqlite::Statement;

namespace {

Json opt_json(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

Json scope_json(const std::optional<actio::BindingScope>& scope) {
	if (!scope) return nullptr;
	return scope->kind == actio::BindingScope::Kind::Project ? Json{{"project", scope->value}} : Json{{"repoPath", scope->value}};
}

//台本どおりに答える要求の口 ({ok: 値} | {error: 文})。来た要求を TS 版の偽の運び口と同じ形で覚える
struct ScriptedRequest {
	const Json& script;
	Json seen = Json::array();
	std::size_t index = 0;

	actio::ActioRequest fn() {
		return [this](const actio::Binding& binding, const std::string& method, const std::string& path, const std::optional<Json>& body) -> Json {
			seen.push_back({{"binding", actio::binding_json(binding)}, {"method", method}, {"path", path}, {"body", body ? *body : Json(nullptr)}});
			if (script.empty()) throw actio::ActioError("script exhausted");
			const auto& step = script[std::min(index++, script.size() - 1)];
			if (step.contains("error")) throw actio::ActioError(step["error"].get<std::string>());
			return step["ok"];
		};
	}
};

//紐付けの読み手 (bindings か bindings_error)。渡された範囲を覚える
struct ScriptedBindings {
	const Json& scenario;
	Json scopes = Json::array();

	ActioBindings fn() {
		return [this](const std::optional<actio::BindingScope>& scope) {
			scopes.push_back(scope_json(scope));
			if (scenario.contains("bindings_error")) throw actio::ActioError(scenario["bindings_error"].get<std::string>());
			return bindings_of(scenario["bindings"]);
		};
	}
};

EnabledProject project_of(const Json& value) {
	EnabledProject project;
	project.code = value["code"].get<std::string>();
	project.name = value["name"].get<std::string>();
	project.config.conflux_project = value["config"]["conflux_project"].get<std::string>();
	project.config.praeforma_project = value["config"]["praeforma_project"].get<std::string>();
	project.config.actio_assignee = opt_text(value["config"], "actio_assignee");
	return project;
}

Json result_json(const ActioTaskResult& result) {
	if (result.ok) return {{"ok", true}, {"taskId", result.task_id}};
	return {{"ok", false}, {"retryable", result.retryable}, {"reason", result.reason}};
}

Json outcome_json(const JobOutcome& outcome) {
	switch (outcome.kind) {
	case JobOutcome::Kind::Done: {
		Json out = {{"kind", "done"}};
		if (outcome.payload.set) out["payload"] = opt_json(outcome.payload.value);
		return out;
	}
	case JobOutcome::Kind::Failed: return {{"kind", "failed"}, {"reason", outcome.reason}};
	case JobOutcome::Kind::Retry:
		return {{"kind", "retry"}, {"reason", outcome.reason}, {"delayMs", outcome.delay_ms}, {"countAttempt", outcome.count_attempt}};
	}
	return nullptr;
}

Json record_json(const EventInput& input) {
	return {{"event_key", input.event_key}, {"kind", input.kind}, {"project_code", input.project_code}, {"target_key", opt_json(input.target_key)},
		{"origin", input.origin}, {"summary", input.summary}};
}

Json tides_json(const std::vector<TideView>& tides) {
	Json out = Json::array();
	for (const auto& tide : tides) out.push_back({{"slug", tide.slug}, {"title", opt_json(tide.title)}, {"state", opt_json(tide.state)}});
	return out;
}

Json propose_json(const ProposeResult& result) {
	Json out = {{"kind", result.kind}};
	if (result.message) out["message"] = *result.message;
	return out;
}

Json write_json(const ConfluxWriteResult& result) {
	Json out = {{"ok", result.ok}};
	if (result.message) out["message"] = *result.message;
	return out;
}

RawEnv env_of(const Json& env) {
	return [env](const char* name) -> std::optional<std::string> {
		const auto found = env.find(name);
		if (found == env.end()) return std::nullopt;
		return found->get<std::string>();
	};
}

struct FakeLedger final : StageLedger {
	std::optional<ObservedEvent> origin;
	std::optional<std::string> latest_summary(const std::string&, const std::string&) const override { return std::nullopt; }
	bool has_event(const std::string&) const override { return false; }
	std::optional<ObservedEvent> find_event(const std::string&) const override { return origin; }
};

struct FakeWriter final : EventWriter {
	std::vector<EventInput> recorded;
	bool record(const EventInput& input) override {
		recorded.push_back(input);
		return true;
	}
};

struct FakeActioWriter final : ActioTaskWriter {
	ActioTaskResult result;
	std::vector<ActioTaskInput> creates;
	ActioTaskResult create(const EnabledProject&, const ActioTaskInput& input) override {
		creates.push_back(input);
		return result;
	}
};

} // namespace

LAPILLI_TEST("parity: 紐付けの選び方と一覧の絞り込み (selectGen5ActioBinding・gen5ActioTaskQuery)") {
	for (const auto& s : fixture()["gen5_select"]) {
		const auto candidates = bindings_of(s["candidates"]);
		try {
			const auto chosen = select_actio_binding(candidates, s["code"].get<std::string>());
			const auto it = std::find(candidates.begin(), candidates.end(), chosen);
			LAPILLI_CHECK_EQ(static_cast<int>(it - candidates.begin()), want(s, "index").get<int>());
		} catch (const SourceFailure& e) {
			LAPILLI_CHECK_EQ(std::string(source_error_code_name(e.code())), want(s, "error_code").get<std::string>());
			LAPILLI_CHECK_EQ(Json(e.what()).dump(), want(s, "error").dump());
		}
	}
	for (const auto& s : fixture()["gen5_query"]) {
		actio::Binding binding;
		binding.project_id = s["binding"]["projectId"].get<std::string>();
		binding.team_id = opt_text(s["binding"], "teamId");
		Json query = Json::array();
		for (const auto& [name, value] : actio_task_query(binding)) query.push_back(Json::array({name, value}));
		LAPILLI_CHECK(same(query, s["query"], "gen5 query"));
	}
}

LAPILLI_TEST("parity: Gen5 の状態の Actio の源 (ActioGen5Tasks.openTasks) 13 通り") {
	int count = 0;
	for (const auto& s : fixture()["gen5_open_tasks"]) {
		++count;
		const auto name = s["name"].get<std::string>();
		ScriptedRequest request{s["script"]};
		ScriptedBindings bindings{s};
		const ActioGen5Tasks source(request.fn(), bindings.fn(), s.contains("max_pages") ? s["max_pages"].get<int>() : kActioMaxPages);
		try {
			const auto result = source.open_tasks("ICE", "ICE name");
			Json tasks = Json::array();
			for (const auto& task : result.tasks) {
				tasks.push_back({{"id", task.id}, {"title", task.title}, {"status", task.status}, {"executor_type", opt_json(task.executor_type)},
					{"sprint_id", opt_json(task.sprint_id)}, {"updated_at", opt_json(task.updated_at)}});
			}
			LAPILLI_CHECK(same(Json{{"tasks", tasks}, {"truncated", result.truncated}}, want(s, "result"), name + " result"));
			LAPILLI_CHECK(!s.contains("error"));
		} catch (const SourceFailure& e) {
			LAPILLI_CHECK_EQ(std::string(source_error_code_name(e.code())), want(s, "error_code").get<std::string>());
			LAPILLI_CHECK_EQ(Json(e.what()).dump(), want(s, "error").dump());
		}
		LAPILLI_CHECK(same(request.seen, s["requests"], name + " requests"));
		LAPILLI_CHECK(same(bindings.scopes, s["scopes"], name + " scopes"));
	}
	LAPILLI_CHECK_EQ(count, 13);
}

LAPILLI_TEST("parity: 採用からの Actio のタスクの作成 (ActioGen5TaskWriter) 13 通り") {
	int count = 0;
	for (const auto& s : fixture()["gen5_writer"]) {
		++count;
		const auto name = s["name"].get<std::string>();
		ScriptedRequest request{s["script"]};
		ScriptedBindings bindings{s};
		ActioGen5TaskWriter writer(request.fn(), bindings.fn());
		const auto& in = s["input"];
		const auto result = writer.create(project_of(s["project"]),
			ActioTaskInput{in["sourceRef"].get<std::string>(), in["title"].get<std::string>(), in["description"].get<std::string>()});
		LAPILLI_CHECK(same(result_json(result), want(s, "result"), name + " result"));
		LAPILLI_CHECK(same(request.seen, s["requests"], name + " requests"));
		LAPILLI_CHECK(same(bindings.scopes, s["scopes"], name + " scopes"));
	}
	LAPILLI_CHECK_EQ(count, 13);
}

LAPILLI_TEST("サービスとしての紐付けでは、採用のタスクを作りに行かず、再試行もしない") {
	int sent = 0;
	actio::Binding binding;
	binding.project = "P";
	binding.project_id = "P";
	binding.owner_id = actio::kServiceOwner;
	binding.auth_mode = "service";
	binding.team_id = "team-1";
	ActioGen5TaskWriter writer([&sent](const actio::Binding&, const std::string&, const std::string&, const std::optional<Json>&) { ++sent; return Json::object(); },
		[&binding](const std::optional<actio::BindingScope>&) { return std::vector<actio::Binding>{binding}; });
	EnabledProject project;
	project.code = "P";
	project.name = "P";
	const auto result = writer.create(project, ActioTaskInput{"ref", "題", "本文"});
	LAPILLI_CHECK(!result.ok && !result.retryable);
	LAPILLI_CHECK_EQ(result.reason, std::string("この Actio の紐付けは読み取りだけです"));
	LAPILLI_CHECK_EQ(sent, 0);
}

LAPILLI_TEST("parity: 採用のジョブ (Gen5AdoptionJob) 8 通り") {
	int count = 0;
	for (const auto& s : fixture()["adoption"]) {
		++count;
		const auto name = s["name"].get<std::string>();
		FakeLedger ledger;
		if (s["origin"].is_object()) {
			const auto& o = s["origin"];
			ledger.origin = ObservedEvent{o["event_key"].get<std::string>(), o["source"].get<std::string>(), o["kind"].get<std::string>(),
				o["project_code"].get<std::string>(), opt_text(o, "target_key"), o["origin"].get<std::string>(), o["summary"].get<std::string>(),
				opt_text(o, "ref_url")};
		}
		FakeWriter writer;
		FakeActioWriter actio;
		const auto& r = want(s, "result");
		actio.result.ok = r["ok"].get<bool>();
		if (actio.result.ok) actio.result.task_id = r["taskId"].get<std::string>();
		else {
			actio.result.retryable = r["retryable"].get<bool>();
			actio.result.reason = r["reason"].get<std::string>();
		}
		AdoptionJob job(AdoptionJobDeps{&ledger, &writer, &actio});
		Job current;
		current.key = "adoption:x";
		current.kind = JobKind::Adoption;
		current.project_code = "ICE";
		current.origin_key = "cf:adoption:1";
		current.state = JobState::Running;
		current.attempts = s["attempts"].get<int>();
		EnabledProject project;
		project.code = "ICE";
		project.name = "ICE name";
		const auto outcome = job.run(current, project);
		Json records = Json::array();
		for (const auto& record : writer.recorded) records.push_back(record_json(record));
		Json creates = Json::array();
		for (const auto& create : actio.creates) {
			creates.push_back({{"sourceRef", create.source_ref}, {"title", create.title}, {"description", create.description}});
		}
		LAPILLI_CHECK(same(outcome_json(outcome), s["outcome"], name + " outcome"));
		//UTF-16 で切って残るサロゲートの片割れは、期待値も U+FFFD に置き換えてある (lone_surrogate_replaced)
		LAPILLI_CHECK(same(records, s["records"], name + " records"));
		LAPILLI_CHECK(same(creates, s["creates"], name + " creates"));
	}
	LAPILLI_CHECK_EQ(count, 8);
}

LAPILLI_TEST("parity: Conflux の潮流一覧・提案の結果・宛先・hook の読み取り") {
	for (const auto& s : fixture()["conflux_tides"]) {
		try {
			const auto tides = tides_json(parse_conflux_tides(s["body"]));
			LAPILLI_CHECK(same(tides, want(s, "result"), "tides " + s["body"].dump()));
		} catch (const std::runtime_error& e) {
			LAPILLI_CHECK_EQ(Json(e.what()).dump(), want(s, "error").dump());
		}
	}
	for (const auto& s : fixture()["conflux_propose"]) {
		try {
			const auto proposed = propose_json(propose_result(s["status"].get<int>(), s["body"]));
			LAPILLI_CHECK(same(proposed, want(s, "result"), "propose " + s["status"].dump()));
		} catch (const std::runtime_error& e) {
			LAPILLI_CHECK_EQ(Json(e.what()).dump(), want(s, "error").dump());
		}
	}
	for (const auto& s : fixture()["conflux_target"]) {
		std::optional<ConfluxHook> hook;
		if (s["hook"].is_object()) hook = ConfluxHook{s["hook"]["base"].get<std::string>(), s["hook"]["token"].get<std::string>()};
		try {
			const auto target = gen5_conflux_target(env_of(s["env"]), hook, s["mode"].get<std::string>());
			LAPILLI_CHECK(same(Json{{"base", target.base}, {"token", opt_json(target.token)}}, want(s, "result"), "target " + s["env"].dump()));
		} catch (const std::invalid_argument& e) {
			LAPILLI_CHECK_EQ(Json(e.what()).dump(), want(s, "error").dump());
		}
	}
	for (const auto& s : fixture()["conflux_hook"]) {
		try {
			const auto hook = read_conflux_hook(env_of(s["env"]));
			LAPILLI_CHECK(same(hook ? Json{{"base", hook->base}, {"token", hook->token}} : Json(nullptr), want(s, "hook"), "hook " + s["env"].dump()));
		} catch (const std::invalid_argument& e) {
			LAPILLI_CHECK_EQ(Json(e.what()).dump(), want(s, "error").dump());
		}
	}
	LAPILLI_CHECK_EQ(parse_gen5_mode(std::nullopt), std::string("org"));
	LAPILLI_CHECK_EQ(parse_gen5_mode(std::string(" SOLO ")), std::string("solo"));
	LAPILLI_CHECK_THROWS_AS(parse_gen5_mode(std::string("team")), std::invalid_argument);
}

LAPILLI_TEST("parity: Conflux の HTTP (要求の形・ヘッダー・結果) 6 通り") {
	int count = 0;
	for (const auto& s : fixture()["conflux_http"]) {
		++count;
		const auto name = s["name"].get<std::string>();
		Json requests = Json::array();
		std::size_t index = 0;
		ConfluxTarget target{s["target"]["base"].get<std::string>(), opt_text(s["target"], "token")};
		const HttpConflux client(target, [&](const ClientRequest& request) {
			Json headers = Json::object();
			for (const auto& [key, value] : request.headers) headers[key] = value;
			requests.push_back({{"url", request.url}, {"method", request.method},
				{"redirect", request.redirect == lapilli::http::RedirectMode::error ? "error" : "other"}, {"headers", headers},
				{"body", request.body.empty() && request.method == "GET" ? Json(nullptr) : Json(request.body)}});
			const auto& responses = s["responses"];
			const auto& r = responses[std::min(index++, responses.size() - 1)];
			ClientResponse response;
			response.status = r["status"].get<int>();
			response.body = r["body"].get<std::string>();
			return response;
		});
		Json results = Json::array();
		for (const auto& call : s["calls"]) {
			const auto op = call["op"].get<std::string>();
			try {
				Json value;
				if (op == "propose") {
					const auto& in = call["input"];
					value = propose_json(client.propose(ProposeInput{in["proposalId"].get<std::string>(), in["projectCode"].get<std::string>(),
						in["title"].get<std::string>(), in["summary"].get<std::string>(), in["evidence"].get<std::vector<std::string>>(),
						in["targetTide"].get<std::string>()}));
				}
				else if (op == "closeTide") {
					value = write_json(client.close_tide(call["project"].get<std::string>(), call["slug"].get<std::string>(), call["reason"].get<std::string>()));
				}
				else if (op == "openTide") {
					const auto& in = call["input"];
					value = write_json(client.open_tide(call["project"].get<std::string>(),
						OpenTideInput{in["slug"].get<std::string>(), in["title"].get<std::string>(), in["concept"].get<std::string>()}));
				}
				else value = tides_json(client.tides(call["project"].get<std::string>()));
				results.push_back({{"ok", value}});
			} catch (const std::runtime_error& e) {
				results.push_back({{"error", e.what()}});
			}
		}
		LAPILLI_CHECK(same(requests, s["requests"], name + " requests"));
		LAPILLI_CHECK(same(results, s["results"], name + " results"));
	}
	LAPILLI_CHECK_EQ(count, 6);
}

namespace {

actio::Binding ice_binding() {
	actio::Binding binding = actio::local_access();
	binding.repo_path = "/srv/ICE";
	binding.project = "ICE";
	binding.project_id = "ICE";
	return binding;
}

actio::TransportOptions local_transport(std::uint16_t port, std::vector<std::string>* warnings) {
	actio::TransportOptions options;
	options.find = [port](std::int64_t) {
		return std::optional<excubitor::Service>(excubitor::parse_service(Json{{"code", "actio"}, {"state", "running"}, {"port", port}}));
	};
	options.timeout_ms = 3000;
	if (warnings) options.warn = [warnings](const std::string& message) { warnings->push_back(message); };
	return options;
}

constexpr const char* kLocalMe = R"({"id":"actio-local","localMode":true,"access":"loopback"})";

} // namespace

LAPILLI_TEST("本物の HTTP: 状態の Actio の源は 503 を 1 回やり直して読み、止まったままなら actio_unavailable") {
	FakeActio fake(12960);
	fake.answer("GET /api/auth/me", {{200, kLocalMe}});
	fake.answer("GET /api/tasks", {{503, R"({"secret":"busy body"})"}, {200, R"({"tasks":[{"id":"T-1","title":"敵を遅らせる","status":"open","executorType":"ai"}]})"}});
	std::vector<std::string> warnings;
	actio::Transport transport(local_transport(12960, &warnings));
	const auto request = [&transport](const actio::Binding& b, const std::string& m, const std::string& p, const std::optional<Json>& body) {
		return transport.request(b, m, p, body);
	};
	const ActioGen5Tasks source(request, [](const std::optional<actio::BindingScope>&) { return std::vector<actio::Binding>{ice_binding()}; });
	const auto result = source.open_tasks("ICE", "ICE");
	LAPILLI_CHECK_EQ(result.tasks.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(result.tasks[0].title, std::string("敵を遅らせる"));
	LAPILLI_CHECK(result.tasks[0].executor_type == std::optional<std::string>("ai"));
	LAPILLI_CHECK(!result.truncated);
	LAPILLI_CHECK_EQ(fake.count("GET /api/tasks"), std::size_t{2});
	{
		std::lock_guard lock(fake.mutex);
		const auto& last = fake.seen.back();
		LAPILLI_CHECK_EQ(last.path, std::string("/api/tasks"));
		LAPILLI_CHECK(last.query.find("status=open%2Cin_progress%2Cblocked") != std::string::npos);
		LAPILLI_CHECK(last.query.find("limit=500") != std::string::npos);
		//ローカルの持ち主はトークン無し。読み取りには指示者のヘッダも付かない
		LAPILLI_CHECK(!last.header("authorization"));
		LAPILLI_CHECK(!last.header("x-actio-acting-for"));
	}
	fake.answer("GET /api/tasks", {{503, R"({"secret":"busy body"})"}});
	try {
		source.open_tasks("ICE", "ICE");
		LAPILLI_CHECK(false);
	} catch (const SourceFailure& e) {
		LAPILLI_CHECK(e.code() == SourceErrorCode::ActioUnavailable);
		LAPILLI_CHECK_EQ(std::string(e.what()), std::string("Actio からタスクを読めませんでした"));
	}
	for (const auto& message : warnings) LAPILLI_CHECK(message.find("busy body") == std::string::npos);
}

LAPILLI_TEST("本物の HTTP: 作成は 5xx・届かないを再試行に、4xx を再試行しない失敗にし、書き込みは 1 回しか送らない") {
	FakeActio fake(12961);
	fake.answer("GET /api/auth/me", {{200, kLocalMe}});
	fake.answer("GET /api/teams", {{200, R"({"teams":[{"id":"team-1","role":"leader"}]})"}});
	fake.answer("POST /api/tasks", {{500, "{}"}, {422, R"({"error":"bad"})"}, {201, R"({"task":{"id":"T-9"}})"}});
	actio::Transport transport(local_transport(12961, nullptr));
	auto binding = ice_binding();
	binding.team_id = "team-1";
	ActioGen5TaskWriter writer([&transport](const actio::Binding& b, const std::string& m, const std::string& p, const std::optional<Json>& body) {
		return transport.request(b, m, p, body);
	}, [binding](const std::optional<actio::BindingScope>&) { return std::vector<actio::Binding>{binding}; });
	EnabledProject project;
	project.code = "ICE";
	project.name = "ICE";
	const ActioTaskInput input{"gen5-adoption-x", "採用: 案 B", "本文"};
	const auto first = writer.create(project, input);
	LAPILLI_CHECK(!first.ok && first.retryable);
	LAPILLI_CHECK_EQ(first.reason, std::string("Actio に届きませんでした"));
	const auto second = writer.create(project, input);
	LAPILLI_CHECK(!second.ok && !second.retryable);
	LAPILLI_CHECK_EQ(second.reason, std::string("Actio がタスクを受け付けませんでした"));
	const auto third = writer.create(project, input);
	LAPILLI_CHECK(third.ok);
	LAPILLI_CHECK_EQ(third.task_id, std::string("T-9"));
	LAPILLI_CHECK_EQ(fake.count("POST /api/tasks"), std::size_t{3});
	{
		std::lock_guard lock(fake.mutex);
		const auto& post = fake.seen.back();
		const auto body = lapilli::json::parse(post.body);
		LAPILLI_CHECK_EQ(body["source"].get<std::string>(), std::string("concordia.gen5.v1"));
		LAPILLI_CHECK_EQ(body["sourceRef"].get<std::string>(), std::string("gen5-adoption-x"));
		LAPILLI_CHECK_EQ(body["teamId"].get<std::string>(), std::string("team-1"));
		//ローカルのチームのタスクには持ち主を担当者にする
		LAPILLI_CHECK_EQ(body["assigneeId"].get<std::string>(), std::string("actio-local"));
		LAPILLI_CHECK(!post.header("authorization"));
	}
	//Actio が止まっている (届かない) のも再試行
	actio::Transport down(local_transport(12969, nullptr));
	ActioGen5TaskWriter unreachable([&down](const actio::Binding& b, const std::string& m, const std::string& p, const std::optional<Json>& body) {
		return down.request(b, m, p, body);
	}, [binding](const std::optional<actio::BindingScope>&) { return std::vector<actio::Binding>{binding}; });
	const auto failed = unreachable.create(project, input);
	LAPILLI_CHECK(!failed.ok && failed.retryable);
}

LAPILLI_TEST("本物の HTTP: Conflux は Bearer を付けて潮流を読み、トークン無しなら付けない") {
	FakeActio fake(12962);
	fake.answer("GET /api/projects/ICE/tides", {{200, R"({"tides":[{"slug":"a","title":"A","state":"open"},{"slug":"b","closedAt":"2026-12-01"}]})"}});
	fake.answer("POST /api/hooks/proposals", {{201, "{}"}});
	const HttpConflux conflux(ConfluxTarget{"http://127.0.0.1:12962", std::string("hook-secret")});
	const auto tides = conflux.tides("ICE");
	LAPILLI_CHECK_EQ(tides.size(), std::size_t{2});
	LAPILLI_CHECK(tides[1].state == std::optional<std::string>("closed"));
	LAPILLI_CHECK_EQ(conflux.propose(ProposeInput{"cc-gen5-x", "ICE", "t", "s", {"cc-event:x"}, "a"}).kind, std::string("created"));
	{
		std::lock_guard lock(fake.mutex);
		for (const auto& request : fake.seen) {
			LAPILLI_CHECK(request.header("authorization") == std::optional<std::string>("Bearer hook-secret"));
			LAPILLI_CHECK(request.header("accept") == std::optional<std::string>("application/json"));
		}
		LAPILLI_CHECK(fake.seen.back().header("content-type") == std::optional<std::string>("application/json; charset=utf-8"));
	}
	//個人運用 (トークン無し) は Authorization を付けない。答えの無い道は 404 で投げる
	const HttpConflux personal(ConfluxTarget{"http://127.0.0.1:12962", std::nullopt});
	LAPILLI_CHECK_THROWS_AS(personal.tides("Other"), std::runtime_error);
	{
		std::lock_guard lock(fake.mutex);
		LAPILLI_CHECK(!fake.seen.back().header("authorization"));
	}
}

namespace {

constexpr std::int64_t kNow = 10'000'000;

std::filesystem::path temp_db() {
	return std::filesystem::temp_directory_path() / ("cc-p7b-" + lapilli::crypto::sha256_hex(lapilli::crypto::random_bytes(8)).substr(0, 12) + ".db");
}

lapilli::sqlite::OpenOptions create_options() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	options.busy_timeout_ms = 2000;
	return options;
}

void remove_db(const std::filesystem::path& path) {
	std::error_code ignored;
	std::filesystem::remove(path, ignored);
	std::filesystem::remove(path.string() + "-wal", ignored);
	std::filesystem::remove(path.string() + "-shm", ignored);
}

} // namespace

LAPILLI_TEST("採用のジョブの手: cf:adoption から Actio に 1 件だけ作り、gen5_jobs で終わる。届かなければ pending で再試行") {
	const auto path = temp_db();
	{
		auto db = Database::open(path.string(), create_options());
		db.exec("CREATE TABLE project_codes (code TEXT PRIMARY KEY, project TEXT NOT NULL, repo_path TEXT, repo_origin TEXT)");
		db.exec("INSERT INTO project_codes VALUES ('ICE', 'ICE', NULL, 'MELPOT/ICEUnityProjects')");
	}
	FakeActio fake(12963);
	fake.answer("GET /api/auth/me", {{200, kLocalMe}});
	fake.answer("POST /api/tasks", {{201, R"({"task":{"id":"T-42"}})"}, {503, "{}"}});
	actio::Transport transport(local_transport(12963, nullptr));
	ActioGen5TaskWriter writer([&transport](const actio::Binding& b, const std::string& m, const std::string& p, const std::optional<Json>& body) {
		return transport.request(b, m, p, body);
	}, [](const std::optional<actio::BindingScope>&) { return std::vector<actio::Binding>{ice_binding()}; });
	std::vector<std::string> warnings;
	{
		DriverRuntimeOptions options;
		options.db_path = path.string();
		options.open = create_options();
		options.config = parse_projects_config(std::string(R"({"ICE":{"conflux_project":"ICE","praeforma_project":"p-ice"}})"));
		options.now = [] { return kNow; };
		options.warn = [&warnings](const std::string& w) { warnings.push_back(w); };
		options.actio = &writer;
		auto runtime = DriverRuntime::create(options);
		//手のある種類: 採用のジョブは短い列で回る
		bool adoption_lane = false;
		for (const auto& lane : runtime->runner().lane_kinds()) {
			adoption_lane = adoption_lane || std::find(lane.begin(), lane.end(), JobKind::Adoption) != lane.end();
		}
		LAPILLI_CHECK(adoption_lane);
		auto raw = Database::open(path.string(), create_options());
		const auto ingest = [&raw](const std::string& key) {
			raw.prepare("INSERT INTO management_events (event_key, source, kind, project_code, target_key, origin, summary, ref_url, observed_at, created_at) "
				"VALUES (?, 'cf', 'adoption', 'ICE', 'variant/7', 'human', '案 B を採用', 'https://conflux.example/p/7', 1, 1)")
				.bind_all(key)
				.run();
		};
		ingest("cf:adoption:7");
		runtime->poll_once();
		runtime->driver().idle();
		runtime->runner().drain_all_once();
		const auto key = gen5_job_key(JobKind::Adoption, "cf:adoption:7");
		auto job = runtime->jobs().find(key);
		LAPILLI_CHECK(job.has_value());
		LAPILLI_CHECK(job->state == JobState::Done);
		LAPILLI_CHECK(job->payload == std::optional<std::string>(R"({"taskId":"T-42"})"));
		auto created = raw.prepare("SELECT summary, target_key FROM management_events WHERE source = 'cc' AND kind = 'gen5-actio-task'");
		std::vector<std::string> summaries;
		created.for_each([&summaries](const Statement& s) { summaries.push_back(s.column_text(0) + "|" + s.column_text(1)); });
		LAPILLI_CHECK(summaries == (std::vector<std::string>{"Actio にタスクを作りました (T-42): 採用: 案 B を採用|variant/7"}));
		{
			std::lock_guard lock(fake.mutex);
			const auto body = lapilli::json::parse(fake.seen.back().body);
			LAPILLI_CHECK_EQ(body["sourceRef"].get<std::string>(), "gen5-adoption-" + gen5_digest("cf:adoption:7"));
			LAPILLI_CHECK_EQ(body["title"].get<std::string>(), std::string("採用: 案 B を採用"));
		}
		//同じ採用をもう一度観測しても、ジョブも Actio のタスクも増えない (同じキーで 2 回積まない)
		runtime->driver().on_event(ObservedEvent{"cf:adoption:7", "cf", "adoption", "ICE", std::string("variant/7"), "human", "案 B を採用", std::nullopt});
		runtime->driver().idle();
		runtime->runner().drain_all_once();
		LAPILLI_CHECK_EQ(fake.count("POST /api/tasks"), std::size_t{1});
		//次の採用は Actio が 503: 再試行に回し、回数と理由を残す
		ingest("cf:adoption:8");
		runtime->poll_once();
		runtime->driver().idle();
		runtime->runner().drain_all_once();
		job = runtime->jobs().find(gen5_job_key(JobKind::Adoption, "cf:adoption:8"));
		LAPILLI_CHECK(job.has_value());
		LAPILLI_CHECK(job->state == JobState::Pending);
		LAPILLI_CHECK_EQ(job->attempts, 1);
		LAPILLI_CHECK(job->next_attempt_at == kNow + transport_retry_delay(1));
		LAPILLI_CHECK(job->last_error == std::optional<std::string>("Actio に届きませんでした"));
		//提案・再試遊のジョブには手が無いので取り出さない
		for (const auto& lane : runtime->runner().lane_kinds()) {
			LAPILLI_CHECK(std::find(lane.begin(), lane.end(), JobKind::Proposal) == lane.end());
			LAPILLI_CHECK(std::find(lane.begin(), lane.end(), JobKind::Replay) == lane.end());
		}
		raw.close();
	}
	LAPILLI_CHECK(warnings.empty());
	remove_db(path);
}
