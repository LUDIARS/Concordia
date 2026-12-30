// desk → muse 配線 (CONCORDIA_DESK_DELIVERY=muse)。Actio + 連合台帳の代わりに
// agent_instructions へ agent=muse, type=run_task で積み、指令の状態を依頼へ写す。
#include "agent_instructions/repository.hpp"
#include "desk/router.hpp"
#include "desk/service.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <filesystem>
#include <memory>
#include <string>

#include <stdlib.h>

using namespace concordia;
using namespace concordia::desk;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

//同じ DB を複数の接続で開く (repository は接続を持つ)。テストの間だけの場所
struct TempDb {
	std::string dir;
	std::string path;
	TempDb() {
		char pattern[] = "/tmp/concordia-desk-muse-XXXXXX";
		dir = mkdtemp(pattern);
		path = dir + "/cc.db";
	}
	~TempDb() { std::filesystem::remove_all(dir); }
	Database open() const {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		return Database::open(path, options);
	}
};

struct Fixture {
	TempDb temp;
	std::int64_t now = 1'767'225'600'000;
	int id_counter = 0;
	std::unique_ptr<DeskRepository> desk_repo;
	std::unique_ptr<agent_instructions::InstructionRepository> instructions;
	std::unique_ptr<DeskService> service;
	std::unique_ptr<DeskRouter> router;
	int muse_submits = 0;
	int actio_calls = 0;

	explicit Fixture(std::vector<DeskProject> projects = {{"cc", "Concordia", "/repo/Concordia"}}) {
		{
			auto db = temp.open();
			ensure_desk_schema(db);
			desk_repo = std::make_unique<DeskRepository>(std::move(db));
		}
		{
			auto db = temp.open();
			agent_instructions::ensure_instruction_schema(db);
			agent_instructions::InstructionPorts ports;
			ports.now_ms = [this] { return now; };
			instructions = std::make_unique<agent_instructions::InstructionRepository>(std::move(db), std::move(ports));
		}
		DeskServicePorts service_ports;
		service_ports.now = [this] { return now; };
		service_ports.id = [this] { return "req-" + std::to_string(++id_counter); };
		service_ports.is_enabled = [] { return true; };
		service_ports.projects = [projects] { return projects; };
		service = std::make_unique<DeskService>(*desk_repo, std::move(service_ports));

		DeskRouterPorts ports;
		ports.now = [this] { return now; };
		ports.projects = [projects] { return projects; };
		//muse 配線では Actio の口を呼ばないことの確認用
		ports.create_task = [this](const DeskRequest&, const DeskProject&) {
			++actio_calls;
			return std::string("actio:1");
		};
		ports.task_status = [this](const DeskProject&, const std::string&) {
			++actio_calls;
			return std::string("pending");
		};
		ports.delivery = DeskDelivery::muse;
		auto* repo = instructions.get();
		ports.muse_submit = [this, repo](const DeskRequest& request, const DeskProject& project) {
			++muse_submits;
			agent_instructions::RegisterInput input;
			input.agent = "muse";
			input.type = "run_task";
			input.title = desk_task_title(request.body);
			input.body = desk_muse_brief(request, project);
			input.params = Json{{"dedupe_key", "desk:" + request.id}, {"desk_request_id", request.id}, {"project", project.code}};
			//main.cpp と同じ再投入 (failed の間 dedupe_key を伸ばす)
			for (int attempt = 0; attempt < 100; ++attempt) {
				const auto once = repo->register_once(input);
				if (!once.duplicate || once.existing_status != "failed") return once.id;
				input.params["dedupe_key"] = input.params["dedupe_key"].get<std::string>() + ":" + once.id;
			}
			throw std::runtime_error("too many failed instructions");
		};
		ports.muse_get = [repo](const std::string& instruction_id) -> std::optional<MuseSnapshot> {
			const auto row = repo->find(instruction_id);
			if (!row) return std::nullopt;
			MuseSnapshot snapshot;
			using S = MuseSnapshot::State;
			if (row->status == "acked") snapshot.state = S::acked;
			else if (row->status == "done") snapshot.state = S::done;
			else if (row->status == "failed") snapshot.state = S::failed;
			else snapshot.state = S::pending;
			snapshot.summary = row->result_summary.value_or("");
			return snapshot;
		};
		router = std::make_unique<DeskRouter>(*desk_repo, std::move(ports));
	}

	DeskRequest submit(const std::string& body, bool trusted = true, const std::optional<std::string>& project = std::nullopt) {
		SubmitDeskInput input;
		input.request_key = "web:client-" + std::to_string(id_counter + 1) + "-xxxx";
		input.requester = "owner";
		input.provider = "claude";
		input.body = body;
		input.project = project;
		input.trusted = trusted;
		const auto outcome = service->submit(input);
		LAPILLI_CHECK(outcome.kind == SubmitDeskOutcome::Kind::created);
		return *outcome.request;
	}

	//retry_at を過ぎさせて 1 件進める
	void tick() {
		now += kDeskPollMs + 1;
		LAPILLI_CHECK(router->tick());
	}
};

} // namespace

LAPILLI_TEST("desk muse: resolved request registers a muse instruction and follows it to finished") {
	Fixture f;
	const auto request = f.submit("[cc] 直してほしい");
	f.tick();
	auto current = f.service->get(request.id);
	LAPILLI_CHECK(current.has_value());
	LAPILLI_CHECK(current->state == DeskState::launching);
	LAPILLI_CHECK_EQ(current->delivery.value_or(""), std::string("sent"));
	LAPILLI_CHECK(current->spawn_id.has_value());
	LAPILLI_CHECK(current->spawn_id->rfind("inst:muse:", 0) == 0);
	LAPILLI_CHECK(!current->task_reference.has_value());	//Actio には登録しない
	LAPILLI_CHECK_EQ(f.actio_calls, 0);
	LAPILLI_CHECK_EQ(f.muse_submits, 1);

	const auto instruction = f.instructions->find(*current->spawn_id);
	LAPILLI_CHECK(instruction.has_value());
	LAPILLI_CHECK_EQ(instruction->agent, std::string("muse"));
	LAPILLI_CHECK_EQ(instruction->type, std::string("run_task"));
	const auto params = lapilli::json::parse(instruction->params);
	LAPILLI_CHECK_EQ(params.at("dedupe_key").get<std::string>(), "desk:" + request.id);
	LAPILLI_CHECK_EQ(params.at("desk_request_id").get<std::string>(), request.id);
	LAPILLI_CHECK_EQ(params.at("project").get<std::string>(), std::string("cc"));
	LAPILLI_CHECK(instruction->body.find("直してほしい") != std::string::npos);

	//pending の間は launching / sent のまま
	f.tick();
	current = f.service->get(request.id);
	LAPILLI_CHECK(current->state == DeskState::launching);
	LAPILLI_CHECK_EQ(current->delivery.value_or(""), std::string("sent"));

	//ack で claimed / running
	LAPILLI_CHECK(f.instructions->ack(*current->spawn_id, "muse").kind ==
		agent_instructions::AckOutcome::Kind::accepted);
	f.tick();
	current = f.service->get(request.id);
	LAPILLI_CHECK(current->state == DeskState::running);
	LAPILLI_CHECK_EQ(current->delivery.value_or(""), std::string("claimed"));

	//done で finished へ直行
	LAPILLI_CHECK(f.instructions->record_result(*current->spawn_id, "muse", "done", "直した", std::nullopt).kind ==
		agent_instructions::ResultOutcome::Kind::accepted);
	f.tick();
	current = f.service->get(request.id);
	LAPILLI_CHECK(current->state == DeskState::finished);
	LAPILLI_CHECK(!current->routing_issue.has_value());
	LAPILLI_CHECK_EQ(f.actio_calls, 0);
}

LAPILLI_TEST("desk muse: failed instruction is a launch issue and retry-launch registers a new one") {
	Fixture f;
	const auto request = f.submit("[cc] 失敗する依頼");
	f.tick();
	auto current = f.service->get(request.id);
	const auto first_instruction = *current->spawn_id;
	LAPILLI_CHECK(f.instructions->ack(first_instruction, "muse").kind == agent_instructions::AckOutcome::Kind::accepted);
	f.tick();
	LAPILLI_CHECK(f.instructions->record_result(first_instruction, "muse", "failed", "できなかった", std::nullopt).kind ==
		agent_instructions::ResultOutcome::Kind::accepted);
	f.tick();
	current = f.service->get(request.id);
	LAPILLI_CHECK_EQ(current->routing_issue.value_or(""), std::string("launch"));
	LAPILLI_CHECK(current->error.has_value());
	LAPILLI_CHECK(current->error->find("できなかった") != std::string::npos);
	LAPILLI_CHECK(!current->delivery.has_value());

	//retry-launch で積み直すと、failed の指令とは別の新しい指令になる
	LAPILLI_CHECK(f.service->retry_launch(request.id).has_value());
	f.tick();
	current = f.service->get(request.id);
	LAPILLI_CHECK(current->state == DeskState::launching);
	LAPILLI_CHECK(current->spawn_id.has_value());
	LAPILLI_CHECK(*current->spawn_id != first_instruction);
	LAPILLI_CHECK_EQ(f.instructions->find(*current->spawn_id)->status, std::string("pending"));

	//2 件目も失敗して再度 retry すると、3 件目の新しい指令になる
	const auto second_instruction = *current->spawn_id;
	LAPILLI_CHECK(f.instructions->record_result(second_instruction, "muse", "failed", "また失敗", std::nullopt).kind ==
		agent_instructions::ResultOutcome::Kind::accepted);
	f.tick();
	LAPILLI_CHECK(f.service->retry_launch(request.id).has_value());
	f.tick();
	current = f.service->get(request.id);
	LAPILLI_CHECK(current->spawn_id.has_value());
	LAPILLI_CHECK(*current->spawn_id != first_instruction);
	LAPILLI_CHECK(*current->spawn_id != second_instruction);
	LAPILLI_CHECK_EQ(f.instructions->find(*current->spawn_id)->status, std::string("pending"));
}

LAPILLI_TEST("desk muse: untrusted request is stopped with a routing issue, not sent to muse") {
	Fixture f;
	const auto request = f.submit("[cc] 外からの依頼", false);
	f.tick();
	const auto current = f.service->get(request.id);
	LAPILLI_CHECK_EQ(current->routing_issue.value_or(""), std::string("delivery"));
	LAPILLI_CHECK(current->error.has_value());
	LAPILLI_CHECK(current->error->find("Muse") != std::string::npos);
	LAPILLI_CHECK(!current->spawn_id.has_value());
	LAPILLI_CHECK_EQ(f.muse_submits, 0);
	LAPILLI_CHECK(f.instructions->poll("muse", "pending", 10).empty());
	//止まった依頼は振り分けの対象から外れる (次の tick で掴み直さない)
	f.now += kDeskPollMs + 1;
	LAPILLI_CHECK(!f.router->tick());
}

LAPILLI_TEST("desk muse: env seed projects parse and merge over the registry") {
	const auto seed = parse_desk_projects_env(R"([{"code":"CC","project":"Concordia","repo_path":"/seed/Concordia"},{"code":"li","project":"Lictor","repo_path":"/seed/Lictor"}])");
	LAPILLI_CHECK_EQ(seed.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(seed[0].code, std::string("cc"));
	LAPILLI_CHECK_EQ(seed[0].name, std::string("Concordia"));

	const std::vector<DeskProject> registry = {{"cc", "Concordia", "/registry/Concordia"}, {"nx", "Nexus", "/registry/Nexus"}};
	const auto merged = merge_desk_projects(registry, seed);
	LAPILLI_CHECK_EQ(merged.size(), std::size_t{3});
	//env 優先: cc は seed の repo_path、登録簿だけの nx は残る
	LAPILLI_CHECK_EQ(merged[0].repo_path, std::string("/seed/Concordia"));
	LAPILLI_CHECK_EQ(merged[1].code, std::string("nx"));
	LAPILLI_CHECK_EQ(merged[2].code, std::string("li"));

	//登録簿が空でも seed だけで解決できる
	Fixture f(seed);
	const auto request = f.submit("Lictor を直して", true, "li");
	f.tick();
	const auto current = f.service->get(request.id);
	LAPILLI_CHECK(current->state == DeskState::launching);
	LAPILLI_CHECK_EQ(current->project_code.value_or(""), std::string("li"));
	LAPILLI_CHECK_EQ(current->routing_repo.value_or(""), std::string("/seed/Lictor"));

	//形が壊れていれば例外
	bool threw = false;
	try {
		parse_desk_projects_env(R"({"code":"cc"})");
	} catch (const std::invalid_argument&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	threw = false;
	try {
		parse_desk_projects_env(R"([{"code":"cc","project":"Concordia"}])");
	} catch (const std::invalid_argument&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
}
