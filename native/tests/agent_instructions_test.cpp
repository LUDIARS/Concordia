// 外部エージェント宛て指令キュー (agent_instructions) の遷移・再配信と口。
// 仕様は TS 版 src/agent-instructions/ と INSTRUCTIONS_FOR_HOME_CC.md §3。
#include "agent_instructions/repository.hpp"
#include "http/instructions_routes.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <memory>
#include <string>

using namespace concordia;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return Database::open(":memory:", options);
}

struct Fixture {
	std::int64_t now = 1'767'225'600'000;	//2026-01-01T00:00:00Z
	int random_counter = 0;
	std::unique_ptr<agent_instructions::InstructionRepository> repo;

	Fixture() {
		auto db = memory_db();
		agent_instructions::ensure_instruction_schema(db);
		agent_instructions::InstructionPorts ports;
		ports.now_ms = [this] { return now; };
		ports.random_hex = [this](std::size_t bytes) {
			//決定的な hex (呼び出しごとに変わる)
			std::string out;
			for (std::size_t i = 0; i < bytes * 2; ++i) out += "0123456789abcdef"[(random_counter + static_cast<int>(i)) % 16];
			++random_counter;
			return out;
		};
		repo = std::make_unique<agent_instructions::InstructionRepository>(std::move(db), std::move(ports));
	}

	agent_instructions::RegisterInput input(const std::string& title = "件名") {
		agent_instructions::RegisterInput in;
		in.agent = "muse";
		in.type = "run_task";
		in.title = title;
		in.body = "本文";
		return in;
	}
};

lapilli::http::ServerRequest request(const std::string& method, const std::string& path, const std::string& body = {},
	const std::string& query = {}) {
	lapilli::http::ServerRequest r;
	r.method = method;
	r.path = path;
	r.query = query;
	r.body = body;
	r.remote_address = "127.0.0.1";
	if (!body.empty()) r.headers.push_back({"content-type", "application/json"});
	return r;
}

Json body_json(const lapilli::http::ServerResponse& response) {
	return lapilli::json::parse(response.body);
}

} // namespace

LAPILLI_TEST("instruction queue does not attach a second consumer to the parent delivery ledger") {
	auto db = memory_db();
	agent_instructions::ensure_instruction_schema(db);
	db.exec("CREATE TABLE cron_agent_deliveries (instruction_id TEXT PRIMARY KEY)");
	bool refused = false;
	try {
		agent_instructions::InstructionRepository legacy(std::move(db));
	} catch (const agent_instructions::InstructionSchemaError&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
}

LAPILLI_TEST("agent_instructions: register issues id and dedupe_key, poll is oldest first") {
	Fixture f;
	const auto first = f.repo->register_instruction(f.input("一つ目"));
	LAPILLI_CHECK(agent_instructions::is_instruction_id(first.id));
	LAPILLI_CHECK(first.id.rfind("inst:muse:20260101T000000Z:", 0) == 0);
	LAPILLI_CHECK_EQ(first.status, std::string("pending"));
	LAPILLI_CHECK_EQ(first.created_at, std::string("2026-01-01T00:00:00Z"));
	LAPILLI_CHECK(first.dedupe_key.rfind("dk_", 0) == 0);
	LAPILLI_CHECK_EQ(first.dedupe_key.size(), std::size_t{35});	//dk_ + 32 桁 hex

	f.now += 1000;
	auto second_input = f.input("二つ目");
	second_input.params = Json{{"dedupe_key", "desk:req-1"}, {"project", "cc"}};
	const auto second = f.repo->register_instruction(second_input);
	LAPILLI_CHECK_EQ(second.dedupe_key, std::string("desk:req-1"));

	const auto polled = f.repo->poll("muse", "pending", 10);
	LAPILLI_CHECK_EQ(polled.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(polled[0].id, first.id);
	LAPILLI_CHECK_EQ(polled[1].id, second.id);
	const auto params = lapilli::json::parse(polled[0].params);
	LAPILLI_CHECK_EQ(params.at("dedupe_key").get<std::string>(), first.dedupe_key);
	LAPILLI_CHECK(f.repo->poll("dots", "pending", 10).empty());
}

LAPILLI_TEST("agent_instructions: ack and result transitions with duplicates and conflicts") {
	Fixture f;
	const auto created = f.repo->register_instruction(f.input());
	//別の agent は見えない (404 相当)
	LAPILLI_CHECK(f.repo->ack(created.id, "dots").kind == agent_instructions::AckOutcome::Kind::not_found);
	const auto acked = f.repo->ack(created.id, "muse");
	LAPILLI_CHECK(acked.kind == agent_instructions::AckOutcome::Kind::accepted);
	LAPILLI_CHECK_EQ(acked.acked_at, std::string("2026-01-01T00:00:00Z"));
	LAPILLI_CHECK(f.repo->ack(created.id, "muse").kind == agent_instructions::AckOutcome::Kind::duplicate);

	const auto done = f.repo->record_result(created.id, "muse", "done", "完了", Json{{"b", 1}, {"a", 2}});
	LAPILLI_CHECK(done.kind == agent_instructions::ResultOutcome::Kind::accepted);
	//キー順が違っても同じ結果は duplicate
	LAPILLI_CHECK(f.repo->record_result(created.id, "muse", "done", "完了", Json{{"a", 2}, {"b", 1}}).kind ==
		agent_instructions::ResultOutcome::Kind::duplicate);
	//異なる結果は衝突
	LAPILLI_CHECK(f.repo->record_result(created.id, "muse", "failed", "完了", std::nullopt).kind ==
		agent_instructions::ResultOutcome::Kind::conflict);
	LAPILLI_CHECK(f.repo->record_result(created.id, "muse", "done", "別の要約", std::nullopt).kind ==
		agent_instructions::ResultOutcome::Kind::conflict);
	//終了済みへの ack は衝突
	LAPILLI_CHECK(f.repo->ack(created.id, "muse").kind == agent_instructions::AckOutcome::Kind::conflict);
	LAPILLI_CHECK(f.repo->poll("muse", "pending", 10).empty());
	const auto row = f.repo->find(created.id);
	LAPILLI_CHECK(row.has_value());
	LAPILLI_CHECK_EQ(row->status, std::string("done"));
	LAPILLI_CHECK_EQ(row->result_summary.value_or(""), std::string("完了"));
}

LAPILLI_TEST("agent_instructions: result from pending records acked_at too") {
	Fixture f;
	const auto created = f.repo->register_instruction(f.input());
	f.now += 5000;
	const auto failed = f.repo->record_result(created.id, "muse", "failed", "だめだった", std::nullopt);
	LAPILLI_CHECK(failed.kind == agent_instructions::ResultOutcome::Kind::accepted);
	const auto row = f.repo->find(created.id);
	LAPILLI_CHECK_EQ(row->status, std::string("failed"));
	LAPILLI_CHECK(row->acked_at.has_value());
	LAPILLI_CHECK_EQ(*row->acked_at, *row->finished_at);
}

LAPILLI_TEST("agent_instructions: acked for 30 minutes returns to pending for redelivery") {
	Fixture f;
	const auto created = f.repo->register_instruction(f.input());
	LAPILLI_CHECK(f.repo->ack(created.id, "muse").kind == agent_instructions::AckOutcome::Kind::accepted);
	f.now += 29LL * 60 * 1000;
	LAPILLI_CHECK(f.repo->poll("muse", "pending", 10).empty());
	f.now += 2LL * 60 * 1000;	//ack から 31 分
	const auto polled = f.repo->poll("muse", "pending", 10);
	LAPILLI_CHECK_EQ(polled.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(polled[0].id, created.id);
	LAPILLI_CHECK_EQ(polled[0].status, std::string("pending"));
	LAPILLI_CHECK(!polled[0].acked_at.has_value());
	//戻った後はもう一度 ack できる
	LAPILLI_CHECK(f.repo->ack(created.id, "muse").kind == agent_instructions::AckOutcome::Kind::accepted);
}

LAPILLI_TEST("agent_instructions: register_once dedupes by dedupe_key") {
	Fixture f;
	auto in = f.input();
	in.params = Json{{"dedupe_key", "desk:req-9"}, {"desk_request_id", "req-9"}, {"project", "cc"}};
	const auto first = f.repo->register_once(in);
	LAPILLI_CHECK(!first.duplicate);
	const auto second = f.repo->register_once(in);
	LAPILLI_CHECK(second.duplicate);
	LAPILLI_CHECK_EQ(second.id, first.id);
	LAPILLI_CHECK_EQ(second.existing_status.value_or(""), std::string("pending"));
	LAPILLI_CHECK_EQ(f.repo->poll("muse", "pending", 10).size(), std::size_t{1});
	const auto found = f.repo->find_by_dedupe_key("desk:req-9");
	LAPILLI_CHECK(found.has_value());
	LAPILLI_CHECK_EQ(found->id, first.id);
}

LAPILLI_TEST("agent_instructions routes: register, poll, ack, result, get") {
	Fixture f;
	http::MuseInstructionRouteDeps deps;
	deps.repo = f.repo.get();
	http::RequestContext local;
	local.admin_actor = web_sso::AdminActor::Allowed;

	const auto created = http::handle_instructions(deps, request("POST", "/v1/instructions",
		R"({"agent":"muse","type":"run_task","title":"件名","body":"本文"})"), local);
	LAPILLI_CHECK(created.has_value());
	LAPILLI_CHECK_EQ(created->status, 201);
	const auto created_body = body_json(*created);
	const auto id = created_body.at("data").at("instruction").at("id").get<std::string>();
	LAPILLI_CHECK_EQ(created_body.at("data").at("instruction").at("status").get<std::string>(), std::string("pending"));

	const auto polled = http::handle_instructions(deps,
		request("GET", "/v1/instructions", {}, "agent=muse&status=pending&limit=10"), local);
	LAPILLI_CHECK_EQ(polled->status, 200);
	const auto instructions = body_json(*polled).at("data").at("instructions");
	LAPILLI_CHECK_EQ(instructions.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(instructions[0].at("id").get<std::string>(), id);
	LAPILLI_CHECK(instructions[0].at("params").at("dedupe_key").is_string());

	const auto acked = http::handle_instructions(deps, request("POST", "/v1/instructions/" + id + "/ack", R"({"agent":"muse"})"), local);
	LAPILLI_CHECK_EQ(acked->status, 202);
	const auto ack_again = http::handle_instructions(deps, request("POST", "/v1/instructions/" + id + "/ack", R"({"agent":"muse"})"), local);
	LAPILLI_CHECK_EQ(ack_again->status, 200);
	LAPILLI_CHECK_EQ(body_json(*ack_again).at("duplicate").get<bool>(), true);

	const auto result = http::handle_instructions(deps,
		request("POST", "/v1/instructions/" + id + "/result", R"({"agent":"muse","status":"done","summary":"完了","detail":{}})"), local);
	LAPILLI_CHECK_EQ(result->status, 202);
	LAPILLI_CHECK_EQ(body_json(*result).at("delivered").get<bool>(), true);
	LAPILLI_CHECK_EQ(body_json(*result).at("failed").get<bool>(), false);
	const auto result_again = http::handle_instructions(deps,
		request("POST", "/v1/instructions/" + id + "/result", R"({"agent":"muse","status":"done","summary":"完了","detail":{}})"), local);
	LAPILLI_CHECK_EQ(result_again->status, 200);
	const auto result_other = http::handle_instructions(deps,
		request("POST", "/v1/instructions/" + id + "/result", R"({"agent":"muse","status":"failed","summary":"完了"})"), local);
	LAPILLI_CHECK_EQ(result_other->status, 409);
	const auto ack_finished = http::handle_instructions(deps, request("POST", "/v1/instructions/" + id + "/ack", R"({"agent":"muse"})"), local);
	LAPILLI_CHECK_EQ(ack_finished->status, 409);

	const auto empty = http::handle_instructions(deps, request("GET", "/v1/instructions", {}, "agent=muse"), local);
	LAPILLI_CHECK(body_json(*empty).at("data").at("instructions").empty());
	const auto state = http::handle_instructions(deps, request("GET", "/v1/instructions/" + id), local);
	LAPILLI_CHECK_EQ(state->status, 200);
	LAPILLI_CHECK_EQ(body_json(*state).at("data").at("instruction").at("status").get<std::string>(), std::string("done"));
	LAPILLI_CHECK_EQ(body_json(*state).at("data").at("instruction").at("resultSummary").get<std::string>(), std::string("完了"));
}

LAPILLI_TEST("agent_instructions routes: validation and loopback-only register") {
	Fixture f;
	http::MuseInstructionRouteDeps deps;
	deps.repo = f.repo.get();
	http::RequestContext local;
	local.admin_actor = web_sso::AdminActor::Allowed;
	http::RequestContext public_side;
	public_side.public_side = true;

	//公開側からの登録は 403
	const auto denied = http::handle_instructions(deps, request("POST", "/v1/instructions",
		R"({"agent":"muse","type":"run_task","title":"件名","body":"本文"})"), public_side);
	LAPILLI_CHECK_EQ(denied->status, 403);
	//接続元が loopback でなくても 403
	auto remote = request("POST", "/v1/instructions", R"({"agent":"muse","type":"run_task","title":"件名","body":"本文"})");
	remote.remote_address = "192.168.1.5";
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, remote, local)->status, 403);
	//未知の項目・許可リスト外の type / agent は 400
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, request("POST", "/v1/instructions",
		R"({"agent":"muse","type":"run_task","title":"件名","body":"本文","priority":1})"), local)->status, 400);
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, request("POST", "/v1/instructions",
		R"({"agent":"muse","type":"shell","title":"件名","body":"本文"})"), local)->status, 400);
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, request("POST", "/v1/instructions",
		R"({"agent":"nobody","type":"run_task","title":"件名","body":"本文"})"), local)->status, 400);
	//poll の query 検査
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, request("GET", "/v1/instructions"), local)->status, 400);
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, request("GET", "/v1/instructions", {}, "agent=muse&limit=21"), local)->status, 400);
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, request("GET", "/v1/instructions", {}, "agent=muse&limit=0"), local)->status, 400);
	//存在しない ID は 404
	LAPILLI_CHECK_EQ(http::handle_instructions(deps,
		request("POST", "/v1/instructions/inst:muse:20261121T000000Z:ffffff/ack", R"({"agent":"muse"})"), local)->status, 404);
	LAPILLI_CHECK_EQ(http::handle_instructions(deps,
		request("POST", "/v1/instructions/nope/result", R"({"agent":"muse","status":"done","summary":"x"})"), local)->status, 404);
	//repo が無ければ生やさない (404 は routes 側)
	http::MuseInstructionRouteDeps off;
	LAPILLI_CHECK(!http::handle_instructions(off, request("GET", "/v1/instructions", {}, "agent=muse"), local).has_value());
}

LAPILLI_TEST("instructions: require a direct local authenticated operator for all verbs") {
	Fixture f;
	http::MuseInstructionRouteDeps deps;
	deps.repo = f.repo.get();
	http::RequestContext pub;
	http::RequestContext admin;
	admin.admin_actor = web_sso::AdminActor::Allowed;
	for (const auto* name : {"Via", "cookie", "x-real-ip", "x-forwarded-port", "cf-ray", "cloudfront-viewer-address", "Sec-Fetch-Site", "X-Concordia-Admin-Token"}) {
		auto req = request("GET", "/v1/instructions", "", "agent=muse");
		req.headers.emplace_back("x-concordia-admin-token", "fixture");
		req.headers.emplace_back(name, "fixture");
		LAPILLI_CHECK_EQ(http::handle_instructions(deps, req, admin)->status, 403);
	}
	pub.public_side = true;
	pub.admin_actor = web_sso::AdminActor::Allowed;
	for (const auto& path : {"/v1/instructions", "/v1/instructions/id", "/v1/instructions/id/ack", "/v1/instructions/id/result"}) {
		for (const auto& verb : {"POST", "GET", "HEAD"}) {
			auto r = request(verb, path);
			LAPILLI_CHECK_EQ(http::handle_instructions(deps, r, {})->status, 403);
			LAPILLI_CHECK_EQ(http::handle_instructions(deps, r, pub)->status, 403);
		}
	}
}

LAPILLI_TEST("scoped Muse: one assignment, no implicit authority or result before ACK") {
	Fixture f;
	auto in = f.input();
	in.params = Json{{"project", "A"}};
	const auto id = f.repo->register_instruction(in).id;
	const auto other = f.repo->register_instruction(in).id;
	http::MuseInstructionRouteDeps deps;
	deps.repo = f.repo.get();
	http::RequestContext ctx;
	auto r = request("GET", "/v1/instructions", "", "agent=muse");
	auto call = [&] { return *http::handle_instructions(deps, r, ctx); };
	r.headers.emplace_back("authorization", "Bearer fixture");
	LAPILLI_CHECK_EQ(call().status, 403);
	http::RelayBinding g{http::RelayOp::poll, "muse", "A", id, INT64_MAX};
	deps.verify_relay = [&](const auto& req) -> std::optional<http::RelayBinding> {
		if (req.header("authorization") != "Bearer fixture") return {};
		return g;
	};
	const auto rows = body_json(call())["data"]["instructions"];
	LAPILLI_CHECK_EQ(rows.size(), 1u);
	LAPILLI_CHECK(rows.at(0).at("id") == id);
	r.headers.emplace_back("Authorization", "Bearer fixture");
	LAPILLI_CHECK_EQ(call().status, 403);
	r.headers.pop_back();
	g.project = "B";
	LAPILLI_CHECK_EQ(call().status, 403);
	g.project = "A";
	g.expires_ms = 1;
	LAPILLI_CHECK_EQ(call().status, 403);
	g.expires_ms = INT64_MAX;
	ctx.public_side = true;
	LAPILLI_CHECK_EQ(call().status, 403);
	ctx.public_side = false;
	r = request("POST", "/v1/instructions/" + id + "/result", R"({"agent":"muse","status":"done","summary":"ok"})");
	r.headers.emplace_back("authorization", "Bearer fixture");
	g.op = http::RelayOp::result;
	LAPILLI_CHECK_EQ(call().status, 403);
	r.path = "/v1/instructions/" + id + "/ack";
	r.body = R"({"agent":"muse"})";
	LAPILLI_CHECK_EQ(call().status, 403);
	g.op = http::RelayOp::ack;
	r.path = "/v1/instructions/" + other + "/ack";
	LAPILLI_CHECK_EQ(call().status, 403);
	r.path = "/v1/instructions/" + id + "/ack";
	LAPILLI_CHECK_EQ(call().status, 202);
	LAPILLI_CHECK_EQ(call().status, 200);
	g.op = http::RelayOp::result;
	r.path = "/v1/instructions/" + id + "/result";
	r.body = R"({"agent":"muse","status":"done","summary":"ok"})";
	LAPILLI_CHECK_EQ(call().status, 202);
	LAPILLI_CHECK_EQ(call().status, 200);
	LAPILLI_CHECK_EQ(f.repo->find(other)->status, std::string("pending"));
}
