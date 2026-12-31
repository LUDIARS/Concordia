// Domain: taskflow
// P7b: Actio の口 (TS 版 src/taskflow/actio-*.ts・failure.ts の場合を写す)。
// 純粋な部分と運び口の場合は Node 版が書き出した期待値 (native/parity/fixtures/actio.json、
// native/parity/tools/actio.mjs) と突き合わせる。読み取りのやり直しと失敗の扱いは本物の HTTP (偽の Actio) でも見る。
#include "actio/acting_for.hpp"
#include "actio/binding.hpp"
#include "actio/failure.hpp"
#include "actio/runtime.hpp"
#include "actio/task_client.hpp"
#include "actio/task_pages.hpp"
#include "actio/transport.hpp"

#include "actio_fixture.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/test/check.hpp>

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>

using namespace concordia;
using namespace concordia::actio;
using namespace actio_fixture;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;

namespace {

std::optional<int> opt_int(const Json& value) { return value.is_number() ? std::optional<int>(value.get<int>()) : std::nullopt; }

RawEnv env_of(const Json& env) {
	return [env](const char* name) -> std::optional<std::string> {
		const auto found = env.find(name);
		if (found == env.end()) return std::nullopt;
		return found->get<std::string>();
	};
}

std::vector<RepositoryProject> repositories_of(const Json& value) {
	std::vector<RepositoryProject> out;
	for (const auto& item : value) {
		out.push_back({item.at("code").get<std::string>(), item.at("project").get<std::string>(), item.at("repo_path").get<std::string>()});
	}
	return out;
}

std::vector<ActioProject> registered_of(const Json& value) {
	std::vector<ActioProject> out;
	for (const auto& item : value) {
		out.push_back({item.at("code").get<std::string>(), item.at("name").get<std::string>(), item.at("teamIds").get<std::vector<std::string>>()});
	}
	return out;
}

Json projects_json(const std::vector<ActioProject>& projects) {
	Json out = Json::array();
	for (const auto& project : projects) out.push_back({{"code", project.code}, {"name", project.name}, {"teamIds", project.team_ids}});
	return out;
}

//TS 版と違うと分かっている場合 (計画の決定 14: 名前の大小を畳むのは ASCII だけ)
bool non_ascii(const std::string& text) {
	for (const unsigned char c : text) {
		if (c >= 0x80) return true;
	}
	return false;
}

} // namespace

LAPILLI_TEST("parity: 通信の失敗の分け方 (classifyActioRequestFailure)") {
	for (const auto& c : fixture()["request_failure"]) {
		LAPILLI_CHECK_EQ(classify_request_failure(c["method"].get<std::string>(), c["timed_out"].get<bool>(), c["invalid_json"].get<bool>()),
			c["message"].get<std::string>());
	}
}

LAPILLI_TEST("parity: 読み取りのやり直しの間 (actioReadRetryDelay) 540 通り") {
	int count = 0;
	for (const auto& c : fixture()["read_retry"]) {
		const auto delay = read_retry_delay(c["method"].get<std::string>(), c["reason"].get<std::string>(), c["attempt"].get<int>(),
			c["remaining_ms"].get<double>(), opt_int(c["status"]));
		LAPILLI_CHECK(delay == opt_int(c["delay"]));
		++count;
	}
	LAPILLI_CHECK_EQ(count, 540);
}

LAPILLI_TEST("parity: 失敗の文 → code・status・外へ出す文 (describeTaskflowFailure)") {
	for (const auto& c : fixture()["describe"]) {
		const auto d = describe_failure(c["input"].get<std::string>());
		LAPILLI_CHECK_EQ(d.code, c["code"].get<std::string>());
		LAPILLI_CHECK_EQ(d.status, c["status"].get<int>());
		LAPILLI_CHECK_EQ(d.message, c["message"].get<std::string>());
	}
}

LAPILLI_TEST("parity: ページの道と次の cursor") {
	for (const auto& c : fixture()["page_path"]) {
		lapilli::url::QueryList query;
		for (const auto& pair : c["query"]) query.emplace_back(pair[0].get<std::string>(), pair[1].get<std::string>());
		LAPILLI_CHECK_EQ(task_page_path(query, opt_text(c, "cursor")), c["path"].get<std::string>());
	}
	for (const auto& c : fixture()["next_cursor"]) LAPILLI_CHECK(next_task_cursor(c["page"]) == opt_text(c, "cursor"));
}

LAPILLI_TEST("parity: ページ送り (古い 1 ページ・cursor・繰り返し・形の違い)") {
	const lapilli::url::QueryList query{{"scope", "all"}, {"pluginId", "concordia"}};
	const TaskItem item = [](const Json& value) -> std::optional<Json> {
		if (!value.is_object() || !value.contains("id") || !value["id"].is_string()) return std::nullopt;
		return Json{{"id", value["id"]}};
	};
	for (const auto& c : fixture()["pages"]) {
		std::size_t index = 0;
		Json paths = Json::array();
		const auto& pages = c["pages"];
		Json result = nullptr;
		Json error = nullptr;
		try {
			Json rows = Json::array();
			for (auto& row : read_all_tasks([&](const std::string& path) {
					 paths.push_back(path);
					 return pages[std::min(index++, pages.size() - 1)];
				 }, query, item)) {
				rows.push_back(row);
			}
			result = rows;
		} catch (const ActioError& e) {
			error = e.what();
		}
		LAPILLI_CHECK(same(paths, c["paths"], c["name"].get<std::string>()));
		LAPILLI_CHECK(same(result, want(c, "result"), c["name"].get<std::string>()));
		LAPILLI_CHECK(same(error, want(c, "error"), c["name"].get<std::string>()));
	}
}

LAPILLI_TEST("parity: リポジトリの鍵 (repositoryKey)") {
	for (const auto& c : fixture()["repository_key"]) {
		const auto input = c["input"].get<std::string>();
		LAPILLI_CHECK(same(Json(repository_key(input)), c["key"], input));
	}
}

LAPILLI_TEST("parity: 紐付けの設定の読み取り (readActioBindings) 46 通り") {
	int count = 0;
	for (const auto& c : fixture()["read_bindings"]) {
		++count;
		const auto what = c["env"].dump();
		try {
			const auto bindings = read_bindings(env_of(c["env"]));
			LAPILLI_CHECK(c.contains("result"));
			LAPILLI_CHECK(same(bindings_json(bindings), want(c, "result"), what));
		} catch (const ActioError& e) {
			LAPILLI_CHECK(same(Json(e.what()), want(c, "error"), what));
		}
	}
	LAPILLI_CHECK_EQ(count, 46);
}

LAPILLI_TEST("parity: 範囲の当てはめ (matchesActioBindingScope)") {
	for (const auto& c : fixture()["scope_match"]) {
		const auto& binding = c["binding"];
		const bool expected = c["match"].get<bool>();
		const bool actual = matches_scope(binding["project"].get<std::string>(), binding["repoPath"].get<std::string>(), scope_of(c["scope"]));
		const auto scope_project = c["scope"].is_object() ? opt_text(c["scope"], "project") : std::nullopt;
		if (scope_project && non_ascii(*scope_project) && actual != expected) {
			//TS 版は Unicode の toLowerCase。C++ 版は ASCII だけ畳む (計画の決定 14)
			LAPILLI_CHECK(!actual);
			continue;
		}
		LAPILLI_CHECK_EQ(actual, expected);
	}
}

LAPILLI_TEST("parity: 明示の紐付けと登録の発見の合わせ方 (mergeActioProjectBindings)") {
	for (const auto& c : fixture()["merge"]) {
		const auto what = c.dump();
		try {
			const auto merged = merge_project_bindings(bindings_of(c["configured"]), repositories_of(c["repositories"]),
				registered_of(c["registered"]), scope_of(c["scope"]));
			LAPILLI_CHECK(c.contains("result"));
			LAPILLI_CHECK(same(bindings_json(merged), want(c, "result"), what));
		} catch (const ActioError& e) {
			LAPILLI_CHECK(same(Json(e.what()), want(c, "error"), what));
		}
	}
}

LAPILLI_TEST("parity: 紐付けの読み手 (bearer だけなら発見しない・登録の失敗はそのまま)") {
	for (const auto& c : fixture()["reader"]) {
		int called = 0;
		const BindingReader reader(bindings_of(c["configured"]), [&] { return repositories_of(c["repositories"]); },
			[&]() -> std::vector<ActioProject> {
				++called;
				if (c.contains("registered_error")) throw ActioError(c["registered_error"].get<std::string>());
				return registered_of(c["registered"]);
			});
		const auto what = c.dump();
		try {
			LAPILLI_CHECK(same(bindings_json(reader(scope_of(c["scope"]))), want(c, "result"), what));
		} catch (const ActioError& e) {
			LAPILLI_CHECK(same(Json(e.what()), want(c, "error"), what));
		}
		LAPILLI_CHECK_EQ(called, want(c, "registered_called").get<int>());
	}
}

LAPILLI_TEST("parity: チームの範囲・後付け・選び方") {
	for (const auto& c : fixture()["team_in_scope"]) {
		const auto binding = binding_of(c["binding"]);
		const auto team = opt_text(c, "task_team");
		LAPILLI_CHECK_EQ(task_team_in_scope(binding, team), want(c, "in_scope").get<bool>());
		LAPILLI_CHECK(late_bound_team(binding, team) == opt_text(c, "late"));
	}
	for (const auto& c : fixture()["select_team"]) {
		const auto binding = binding_of(c["binding"]);
		try {
			const auto selected = select_team(binding, opt_text(c, "requested"));
			LAPILLI_CHECK(same(binding_json(selected), want(c, "result"), c.dump()));
		} catch (const TeamSelectionError& e) {
			LAPILLI_CHECK_EQ(std::string(e.what()), want(c, "error").get<std::string>());
			LAPILLI_CHECK(same(Json(e.candidates()), want(c, "candidates"), c.dump()));
		}
	}
}

LAPILLI_TEST("parity: Actio の登録の一覧 (GET /api/projects/cc の検査)") {
	for (const auto& c : fixture()["projects_list"]) {
		try {
			LAPILLI_CHECK(same(projects_json(parse_actio_projects(c["body"])), want(c, "result"), c.dump()));
		} catch (const ActioError& e) {
			LAPILLI_CHECK(same(Json(e.what()), want(c, "error"), c.dump()));
		}
	}
}

LAPILLI_TEST("parity: 指示者のヘッダ (withActingFor) と status の写し") {
	for (const auto& c : fixture()["acting_for"]) {
		std::optional<Requester> requester;
		if (c["requester"].is_object()) requester = Requester{c["requester"]["platform"].get<std::string>(), c["requester"]["userId"].get<std::string>()};
		const ActingForScope scope(requester);
		Json headers = Json::object();
		for (const auto& [name, value] : acting_for_headers()) headers[name] = value;
		LAPILLI_CHECK(same(headers, want(c, "headers"), c.dump()));
	}
	LAPILLI_CHECK(acting_for_headers().empty());
	for (const auto& c : fixture()["workflow_status"]) LAPILLI_CHECK_EQ(workflow_status(c["remote"].get<std::string>()), c["local"].get<std::string>());
}

LAPILLI_TEST("指示者の範囲は入れ子で戻る (null は外の指示者を隠す)") {
	const ActingForScope outer(Requester{"discord", "42"});
	LAPILLI_CHECK_EQ(acting_for_headers().size(), std::size_t{1});
	{
		const ActingForScope inner(std::nullopt);
		LAPILLI_CHECK(acting_for_headers().empty());
	}
	LAPILLI_CHECK_EQ(acting_for_headers().front().second, std::string("discord:42"));
}

LAPILLI_TEST("parity: 運び口の場合 (場所・持ち主の確かめ・チーム・やり直し・指示者・ログ) 48 通り") {
	int count = 0;
	for (const auto& s : fixture()["transport"]) {
		++count;
		const auto name = s["name"].get<std::string>();
		Json requests = Json::array();
		std::vector<std::string> logs;
		std::size_t catalog_index = 0;
		std::size_t fetch_index = 0;
		std::size_t now_index = 0;
		TransportOptions options;
		options.find = [&](std::int64_t timeout) -> std::optional<excubitor::Service> {
			LAPILLI_CHECK_EQ(timeout, std::int64_t{10000});
			const auto& catalog = s["catalog"];
			const auto& step = catalog[std::min(catalog_index++, catalog.size() - 1)];
			if (step.is_string()) throw excubitor::ExcubitorError("excubitor timeout");
			if (step.is_null()) return std::nullopt;
			return excubitor::parse_service(step);
		};
		const auto token = opt_text(s, "token");
		options.token = [token](const std::string& env) { return env == "CONCORDIA_ACTIO_TASK_TOKEN" ? token : std::nullopt; };
		options.fetch = [&](const ClientRequest& request) {
			Json headers = Json::object();
			for (const auto& [key, value] : request.headers) headers[key] = value;
			requests.push_back({{"url", request.url}, {"method", request.method},
				{"redirect", request.redirect == lapilli::http::RedirectMode::error ? "error" : "other"}, {"headers", headers},
				{"body", request.body.empty() && request.method == "GET" ? Json(nullptr) : Json(request.body)}});
			const auto& script = s["fetch"];
			if (script.empty()) throw std::runtime_error("script exhausted");
			const auto& step = script[std::min(fetch_index++, script.size() - 1)];
			if (step.contains("throw")) {
				const auto kind = step["throw"].get<std::string>();
				if (kind == "connect") throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "connect failed");
				if (kind == "timeout") throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::timeout, "timed out");
				throw std::runtime_error("private socket detail");
			}
			ClientResponse response;
			response.status = step["status"].get<int>();
			response.body = step["body"].get<std::string>();
			return response;
		};
		options.now = [&]() -> std::int64_t {
			if (!s.contains("now")) return 1000;
			const auto& seq = s["now"];
			return seq[std::min(now_index++, seq.size() - 1)].get<std::int64_t>();
		};
		options.log = [&](const std::string& message) { logs.push_back(message); };
		options.sleep = [](std::int64_t ms) { LAPILLI_CHECK_EQ(ms, std::int64_t{150}); };
		Transport transport(std::move(options));
		Json results = Json::array();
		for (const auto& call : s["calls"]) {
			std::optional<Json> body;
			if (call.contains("body")) body = call["body"];
			std::optional<Requester> requester;
			if (call.contains("requester")) requester = Requester{call["requester"]["platform"].get<std::string>(), call["requester"]["userId"].get<std::string>()};
			try {
				std::optional<ActingForScope> scope;
				if (requester) scope.emplace(requester);
				results.push_back({{"ok", transport.request(binding_of(call["binding"]), call["method"].get<std::string>(),
					call["path"].get<std::string>(), body)}});
			} catch (const ActioError& e) {
				results.push_back({{"error", e.what()}});
			}
		}
		LAPILLI_CHECK(same(requests, s["requests"], name + " requests"));
		LAPILLI_CHECK(same(results, s["results"], name + " results"));
		LAPILLI_CHECK(same(Json(logs), s["logs"], name + " logs"));
		LAPILLI_CHECK_EQ(catalog_index, s["catalog_calls"].get<std::size_t>());
		if (s.contains("now")) LAPILLI_CHECK_EQ(now_index, s["now_calls"].get<std::size_t>());
	}
	LAPILLI_CHECK_EQ(count, 48);
}

namespace {

const char* const kV3 = "concordia.taskflow.v3";

Json wtask(const Json& patch) {
	Json task = {{"id", "t1"}, {"title", "T"}, {"description", "D"}, {"projectId", "P"}, {"ownerId", "actio-local"}, {"teamId", nullptr},
		{"status", "open"}, {"source", kV3}, {"sourceRef", "ref"}, {"pluginId", kV3},
		{"pluginPayload", {{"version", 3}, {"kind", "k"}, {"memory_links", Json::array()}}}, {"createdAt", "2026-12-01T00:00:00Z"}};
	for (const auto& [key, value] : patch.items()) task[key] = value;
	return task;
}

} // namespace

LAPILLI_TEST("parity: タスクの読み書きの芯 (ActioWorkflowClient の list・get・create・setStatus) 25 通り") {
	int count = 0;
	for (const auto& s : fixture()["workflow_client"]) {
		++count;
		const auto name = s["name"].get<std::string>();
		const auto binding = binding_of(s["binding"]);
		Json requests = Json::array();
		std::size_t index = 0;
		const auto source_ref = opt_text(s, "source_ref").value_or("");
		WorkflowClient client([&](const Binding& b, const std::string& method, const std::string& path, const std::optional<Json>& body) -> Json {
			requests.push_back({{"binding", binding_json(b)}, {"method", method}, {"path", path}, {"body", body ? *body : Json(nullptr)}});
			const auto& script = s["script"];
			const auto& step = script[std::min(index++, script.size() - 1)];
			if (step.is_string()) {
				const auto kind = step.get<std::string>();
				if (kind == "echo-create" || kind == "echo-wrong-ref" || kind == "echo-session") {
					Json payload = (*body)["pluginPayload"];
					if (kind == "echo-session") payload["working_session_id"] = "w";
					return {{"task", {{"id", "new-1"}, {"title", (*body)["title"]}, {"description", (*body)["description"]},
						{"projectId", (*body)["projectId"]}, {"ownerId", b.owner_id}, {"teamId", (*body)["teamId"]},
						{"assigneeId", body->contains("assigneeId") ? (*body)["assigneeId"] : Json(nullptr)}, {"status", (*body)["status"]},
						{"source", (*body)["source"]}, {"sourceRef", kind == "echo-wrong-ref" ? Json("x") : (*body)["sourceRef"]},
						{"pluginId", (*body)["pluginId"]}, {"pluginPayload", payload}, {"createdAt", "2026-12-14T00:00:00Z"}}}};
				}
				if (kind == "existing-full") return {{"tasks", Json::array({wtask({{"sourceRef", source_ref}, {"id", "e1"}})})}};
				if (kind == "existing-summary") {
					auto task = wtask({{"sourceRef", source_ref}, {"id", "e1"}});
					task.erase("description");
					return {{"tasks", Json::array({task})}};
				}
				if (kind == "existing-get") return {{"task", wtask({{"sourceRef", source_ref}, {"id", "e1"}})}};
			}
			if (step.contains("error")) throw ActioError(step["error"].get<std::string>());
			return step["ok"];
		});
		Json result = nullptr;
		Json error = nullptr;
		try {
			const auto op = s["op"].get<std::string>();
			if (op == "list") {
				Json listed = Json::array();
				for (auto& task : client.list(binding)) listed.push_back(task);
				result = std::move(listed);
			}
			else if (op == "get") result = client.get(binding, s["id"].get<std::string>());
			else if (op == "set_status") result = client.set_status(binding, s["id"].get<std::string>(), s["status"].get<std::string>());
			else {
				const auto& in = s["input"];
				CreateInput input;
				input.source_ref = in["sourceRef"].get<std::string>();
				input.title = in["title"].get<std::string>();
				input.body = in["body"].get<std::string>();
				input.kind = in["kind"].get<std::string>();
				input.memory_links = in["memoryLinks"].get<std::vector<std::string>>();
				input.status = opt_text(in, "status");
				input.due_at = opt_text(in, "dueAt");
				input.template_name = opt_text(in, "template");
				input.issued_by_session_id = opt_text(in, "issuedBySessionId");
				input.reuse_existing = in.value("reuseExisting", false);
				LAPILLI_CHECK_EQ(WorkflowClient::source_identity(binding, input.source_ref), source_ref);
				const auto created = client.create(binding, input);
				result = {{"task", created.task}, {"existed", created.existed}};
			}
		} catch (const ActioError& e) {
			error = e.what();
		}
		LAPILLI_CHECK(same(requests, s["requests"], name + " requests"));
		LAPILLI_CHECK(same(result, s["result"], name + " result"));
		LAPILLI_CHECK(same(error, s["error"], name + " error"));
	}
	LAPILLI_CHECK_EQ(count, 25);
}

LAPILLI_TEST("登録の一覧は 30 秒だけ覚え、失敗は覚えない") {
	std::int64_t now = 0;
	int loads = 0;
	bool fail = false;
	CachedProjects cache([&]() -> std::vector<ActioProject> {
		++loads;
		if (fail) throw ActioError(kServiceUnavailable);
		return {{"El", "Elegantia", {}}};
	}, [&] { return now; });
	LAPILLI_CHECK_EQ(cache().size(), std::size_t{1});
	now = 29'999;
	cache();
	LAPILLI_CHECK_EQ(loads, 1);
	now = 30'000;
	fail = true;
	LAPILLI_CHECK_THROWS_AS(cache(), ActioError);
	LAPILLI_CHECK_THROWS_AS(cache(), ActioError);
	LAPILLI_CHECK_EQ(loads, 3);
	fail = false;
	cache();
	cache();
	LAPILLI_CHECK_EQ(loads, 4);
}

LAPILLI_TEST("組み立て: 紐付けの設定が壊れていれば起動時に止まり、無ければ登録から見つける") {
	RuntimeOptions broken;
	broken.env = [](const char* name) -> std::optional<std::string> {
		if (std::string(name) == "CONCORDIA_ACTIO_TASK_BINDINGS") return std::string("[{\"repoPath\":\"x\"}]");
		return std::nullopt;
	};
	LAPILLI_CHECK_THROWS_AS(Runtime(std::move(broken)), ActioError);
	RuntimeOptions options;
	options.env = [](const char*) -> std::optional<std::string> { return std::nullopt; };
	options.repositories = [] { return std::vector<RepositoryProject>{{"ICE", "ICE", "/r/ice"}}; };
	Runtime runtime(std::move(options));
	LAPILLI_CHECK(runtime.bindings().configured().empty());
	//Excubitor が無いので登録 (GET /api/projects/cc) が読めない: 失敗をそのまま返す (空の成功にしない)
	LAPILLI_CHECK_THROWS_AS(runtime.binding_reader()(std::nullopt), ActioError);
}

namespace {

excubitor::Service actio_service(int port) {
	return excubitor::parse_service(Json{{"code", "actio"}, {"state", "running"}, {"port", port}});
}

} // namespace

LAPILLI_TEST("本物の HTTP: 読み取りは 503 を 1 回だけやり直し、書き込みはやり直さない。トークンは Bearer で毎回確かめる") {
	FakeActio fake(12966);
	fake.answers["GET /api/auth/me"] = {{200, R"({"id":"owner-1"})"}};
	fake.answers["GET /api/tasks"] = {{503, R"({"secret":"busy"})"}, {200, R"({"tasks":[]})"}};
	fake.answers["POST /api/tasks"] = {{503, R"({})"}, {200, R"({"task":{"id":"t1"}})"}};
	std::vector<std::string> warnings;
	TransportOptions options;
	options.find = [](std::int64_t) { return std::optional<excubitor::Service>(actio_service(12966)); };
	options.token = [](const std::string& name) { return name == "ACTIO_TOKEN" ? std::optional<std::string>(" secret-token ") : std::nullopt; };
	options.timeout_ms = 3000;
	options.warn = [&](const std::string& message) { warnings.push_back(message); };
	Transport transport(std::move(options));
	Binding bearer;
	bearer.repo_path = "/r";
	bearer.project = "R";
	bearer.project_id = "P";
	bearer.owner_id = "owner-1";
	bearer.token_env = "ACTIO_TOKEN";
	const auto listed = transport.request(bearer, "GET", "/api/tasks?scope=all");
	LAPILLI_CHECK(same(listed, Json{{"tasks", Json::array()}}));
	LAPILLI_CHECK_EQ(fake.served["GET /api/tasks"], std::size_t{2});
	try {
		transport.request(bearer, "POST", "/api/tasks", Json{{"title", "x"}});
		LAPILLI_CHECK(false);
	} catch (const ActioError& e) {
		LAPILLI_CHECK_EQ(std::string(e.what()), std::string("Actio task request rejected (503)"));
	}
	LAPILLI_CHECK_EQ(fake.served["POST /api/tasks"], std::size_t{1});
	{
		std::lock_guard lock(fake.mutex);
		for (const auto& request : fake.seen) {
			LAPILLI_CHECK(request.header("authorization") == std::optional<std::string>("Bearer secret-token"));
			LAPILLI_CHECK(request.header("content-type") == std::optional<std::string>("application/json"));
		}
		LAPILLI_CHECK_EQ(fake.seen.back().body, std::string(R"({"title":"x"})"));
	}
	//ログにトークンも本文も出ない
	LAPILLI_CHECK(!warnings.empty());
	for (const auto& message : warnings) {
		LAPILLI_CHECK(message.find("secret") == std::string::npos);
		LAPILLI_CHECK(message.find("busy") == std::string::npos);
	}
}

LAPILLI_TEST("本物の HTTP: 繋がらないポートは読み取りを 1 回やり直してから失敗にし、catalog が止まっていても live が答えれば使う") {
	TransportOptions options;
	options.find = [](std::int64_t) { return std::optional<excubitor::Service>(actio_service(12967)); };
	options.timeout_ms = 10000;	//Windows は閉じたポートへの接続を 2 秒ほどやり直してから断る
	int sleeps = 0;
	options.sleep = [&](std::int64_t ms) {
		++sleeps;
		std::this_thread::sleep_for(std::chrono::milliseconds(ms));
	};
	Transport down(std::move(options));
	try {
		down.request(local_access(), "GET", "/api/projects/cc");
		LAPILLI_CHECK(false);
	} catch (const ActioError& e) {
		LAPILLI_CHECK_EQ(std::string(e.what()), std::string("Actio read connection failed"));
	}
	LAPILLI_CHECK_EQ(sleeps, 1);

	FakeActio fake(12968);
	fake.answers["GET /api/health/live"] = {{200, R"({"status":"ok","service":"actio"})"}};
	fake.answers["GET /api/auth/me"] = {{200, R"({"id":"actio-local","localMode":true,"access":"loopback"})"}};
	fake.answers["GET /api/projects/cc"] = {{200, R"({"projects":[{"code":"ICE","name":"ICE","teamIds":[]}]})"}};
	std::vector<std::string> logs;
	TransportOptions stopped;
	stopped.find = [](std::int64_t) {
		return std::optional<excubitor::Service>(excubitor::parse_service(Json{{"code", "actio"}, {"state", "stopped"}, {"port", 12968}}));
	};
	stopped.log = [&](const std::string& message) { logs.push_back(message); };
	Transport transport(std::move(stopped));
	const auto projects = parse_actio_projects(transport.request(local_access(), "GET", "/api/projects/cc"));
	LAPILLI_CHECK_EQ(projects.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(logs.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(logs[0], std::string("actio-transport: catalog state=stopped port=12968; /api/health/live answered on 12968, using it"));
}

//---- 公開モードの Actio を、サービスとして読む紐付け (C++ 版だけ) ----

namespace {

Json service_entry(const Json& patch = Json::object()) {
	Json entry = {{"repoPath", "/work/p"}, {"project", "P"}, {"projectId", "P"}, {"ownerId", "service:concordia"}, {"authMode", "service"}, {"teamId", "team-1"}};
	for (const auto& [key, value] : patch.items()) entry[key] = value;
	return entry;
}

std::vector<Binding> read_entries(const Json& entries) { return read_bindings(env_of({{"CONCORDIA_ACTIO_TASK_BINDINGS", entries.dump()}})); }

std::string refused_entries(const Json& entries) {
	try {
		read_entries(entries);
	} catch (const ActioError& e) {
		return e.what();
	}
	return "";
}

Binding service_binding() { return read_entries(Json::array({service_entry()})).at(0); }

template <class F> std::string actio_error(F&& run) {
	try {
		run();
	} catch (const ActioError& e) {
		return e.what();
	}
	return "";
}

} // namespace

LAPILLI_TEST("サービスとしての紐付け: 名前とチームを必ず書き、資格や子会社は書けず、登録からの発見はしない") {
	const auto binding = service_binding();
	LAPILLI_CHECK(binding.service() && !binding.local());
	LAPILLI_CHECK_EQ(binding.owner_id, std::string(kServiceOwner));
	const std::string invalid = "Invalid CONCORDIA_ACTIO_TASK_BINDINGS";
	for (const auto& patch : {Json{{"ownerId", "actio-local"}}, Json{{"ownerId", "service:other"}}, Json{{"ownerId", "u1"}}, Json{{"teamId", nullptr}},
			 Json{{"tokenEnv", "TOKEN"}}, Json{{"subsidiaryId", "s1"}}, Json{{"authMode", "Service"}}}) {
		LAPILLI_CHECK_EQ(refused_entries(Json::array({service_entry(patch)})), invalid);
	}
	//ローカルモードの紐付けとは混ぜられない
	LAPILLI_CHECK_EQ(refused_entries(Json::array({service_entry(),
						 Json{{"repoPath", "/work/q"}, {"project", "Q"}, {"projectId", "Q"}, {"ownerId", "actio-local"}, {"authMode", "loopback"}}})),
		invalid);
	int asked = 0;
	const BindingReader reader({binding}, [&asked] { ++asked; return std::vector<RepositoryProject>{{"Q", "Q", "/work/q"}}; },
		[&asked] { ++asked; return std::vector<ActioProject>{{"Q", "Q", {"team-1"}}}; });
	LAPILLI_CHECK(reader() == std::vector<Binding>{binding});
	LAPILLI_CHECK_EQ(asked, 0);
}

LAPILLI_TEST("サービスとしての読み取り: 見えるもの全部をチームで絞り、持ち主が違ってもチームの一致で受け、ほかは止める") {
	const auto binding = service_binding();
	std::vector<std::string> asked;
	Json answer;
	WorkflowClient client([&](const Binding&, const std::string& method, const std::string& path, const std::optional<Json>&) -> Json {
		asked.push_back(method + " " + path);
		return answer;
	});
	const auto listed = [](const Json& task) { return Json{{"tasks", Json::array({task})}, {"nextCursor", nullptr}}; };
	const auto mine = wtask({{"ownerId", "person-1"}, {"teamId", "team-1"}});
	answer = listed(mine);
	LAPILLI_CHECK_EQ(client.list(binding).size(), std::size_t{1});
	LAPILLI_CHECK_EQ(client.list_for_overview(binding).tasks.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(client.list_for_triage(binding, {}).size(), std::size_t{1});
	LAPILLI_CHECK_EQ(asked.size(), std::size_t{3});
	for (const auto& line : asked) {
		LAPILLI_CHECK(line.starts_with("GET /api/tasks?") && line.find("scope=all") != std::string::npos && line.find("team_id=team-1") != std::string::npos);
	}
	answer = Json{{"task", mine}};
	asked.clear();
	LAPILLI_CHECK_EQ(client.get(binding, "t1").at("ownerId"), Json("person-1"));
	LAPILLI_CHECK_EQ(asked.size(), std::size_t{1});	//チームの後付け (書き込み) を試さない
	const std::string mismatch = "Actio task ownership mismatch";
	for (const auto& patch : {Json{{"ownerId", "person-1"}, {"teamId", "team-2"}}, Json{{"ownerId", "service:concordia"}, {"teamId", nullptr}},
			 Json{{"ownerId", "person-1"}, {"teamId", "team-1"}, {"projectId", "Q"}}, Json{{"ownerId", "person-1"}, {"teamId", "team-1"}, {"source", "manual"}}}) {
		answer = Json{{"task", wtask(patch)}};
		LAPILLI_CHECK_EQ(actio_error([&] { client.get(binding, "t1"); }), mismatch);
	}
	LAPILLI_CHECK_EQ(asked.size(), std::size_t{5});
	//サービスでない紐付けは、今までどおり持ち主も見る
	auto local = local_access();
	local.project_id = "P";
	local.team_id = "team-1";
	answer = Json{{"task", mine}};
	LAPILLI_CHECK_EQ(actio_error([&] { client.get(local, "t1"); }), mismatch);
}

LAPILLI_TEST("サービスとしての要求: 通信が無ければ HTTP へ回さず、書き込みは送らずに読み取り専用の失敗にする") {
	int http = 0;
	TransportOptions options;
	options.find = [&http](std::int64_t) -> std::optional<excubitor::Service> { ++http; return std::nullopt; };
	options.fetch = [&http](const ClientRequest&) { ++http; return ClientResponse{}; };
	Transport transport(std::move(options));
	const auto binding = service_binding();
	LAPILLI_CHECK_EQ(actio_error([&] { transport.request(binding, "GET", "/api/tasks/t1"); }), std::string(kServiceLinkRequired));
	LAPILLI_CHECK_EQ(actio_error([&] { transport.request(binding, "PATCH", "/api/tasks/t1", Json{{"status", "done"}}); }), std::string(kServiceReadOnly));
	auto forged = binding;
	forged.owner_id = "actio-local";
	LAPILLI_CHECK_EQ(actio_error([&] { transport.request(forged, "GET", "/api/tasks/t1"); }), std::string("Invalid Actio authentication binding"));
	LAPILLI_CHECK_EQ(http, 0);
	LAPILLI_CHECK_EQ(describe_failure(kServiceReadOnly).status, 403);
	LAPILLI_CHECK_EQ(describe_failure(kServiceLinkRequired).code, std::string("actio_configuration_invalid"));
}
