// Domain: daily-goal-run
// P9 のデイリーゴール (計画の決定 71) のうち C++ 版だけの所: AI の口 (偽の応答)・組み立て・Gateway の受け口・本物の git と記録からの証跡・守り。
#include "ai/desk.hpp"
#include "app/daily_goal_runtime.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/process.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <atomic>
#include <chrono>
#include <concepts>
#include <thread>

using namespace concordia;
using namespace concordia::test;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;

namespace {

const std::string kGuild = "100000000000000001";
const std::string kChannel = "100000000000000071";
const std::string kUser = "100000000000000050";
const std::string kPost = "プロジェクト: cc\nゴール: 出荷する\n受入条件: PR がマージされる\ntask: t1";

ClientResponse json_answer(int status, const Json& body) {
	ClientResponse out;
	out.status = status;
	out.body = lapilli::json::stringify(body);
	return out;
}

//答えを決めておく AI。予算の表は本物
struct FakeAi {
	std::vector<Json> requests;
	std::atomic<int> asked{0};	//requests の数。ほかの糸から見る
	std::atomic<bool> held{false};	//応答を止めておく
	std::vector<Json> answers;
	org::Store store;
	ai::BudgetStore budget;
	std::unique_ptr<ai::Caller> caller;
	std::unique_ptr<ai::CallerDesk> desk;

	explicit FakeAi(const TempDb& files, bool enabled = true) : store(prepared(files.open()), ai::budget_integer_columns()), budget(store, {shared::now_ms, shared::random_uuid}) {
		budget.put_org("anthropic", {{}, {100'000'000, std::nullopt}, 0}, "");
		ai::Caller::Deps deps;
		deps.enabled = enabled;
		deps.api_key = "secret-key";
		deps.now_ms = shared::now_ms;
		deps.fetch = [this](const ClientRequest& request) {
			requests.push_back(lapilli::json::parse(request.body));
			++asked;
			while (held && !(request.cancel && *request.cancel)) std::this_thread::sleep_for(std::chrono::milliseconds(5));
			if (requests.size() > answers.size()) throw std::runtime_error("no answer");
			return json_answer(200, answers[requests.size() - 1]);
		};
		caller = std::make_unique<ai::Caller>(&budget, std::move(deps));
		desk = std::make_unique<ai::CallerDesk>(*caller, shared::now_ms);
	}
	static lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
		ai::ensure_budget_schema(db);
		return db;
	}
	void answer(const Json& body, const std::string& stop = "end_turn") {
		answers.push_back(Json{{"type", "message"}, {"model", "claude-sonnet-5-5"}, {"stop_reason", stop}, {"content", Json::array({Json{{"type", "text"}, {"text", lapilli::json::stringify(body)}}})},
			{"usage", Json{{"input_tokens", 100}, {"output_tokens", 10}}}});
	}
};

template <std::predicate F>
bool eventually(F&& check) {
	for (int i = 0; i < 500; ++i) {
		if (check()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	return false;
}

//答えが来るまで同じ仕事を見に行く
template <std::invocable F>
auto settled(F&& ask) {
	auto result = ask();
	LAPILLI_CHECK(result || eventually([&] { return (result = ask()).has_value(); }));
	return std::move(*result);
}

void git(const std::string& dir, std::vector<std::string> args) {
	lapilli::process::Spec spec;
	spec.argv = {"git", "-C", dir, "-c", "user.name=t", "-c", "user.email=t@example.com", "-c", "commit.gpgsign=false"};
	spec.argv.insert(spec.argv.end(), args.begin(), args.end());
	LAPILLI_CHECK(lapilli::process::run(spec).ok());
}

struct Runtime {
	TempDb files;
	config::MapEnv env;
	settings::ConfigTables tables{files.open(), box()};
	projects::ProjectCodesRepository projects{project_db()};
	pr::PrRecordsRepository prs{pr_db()};
	FakeAi ai{files};
	std::mutex mutex;	//Discord への要求は配達の糸からも来る
	std::vector<std::pair<std::string, Json>> sent;
	bool revisor_down = false;
	std::unique_ptr<app::DailyGoalRuntime> runtime;

	lapilli::sqlite::Database project_db() const {
		auto db = files.open();
		projects::ensure_project_codes_schema(db);
		return db;
	}
	lapilli::sqlite::Database pr_db() const {
		auto db = files.open();
		pr::ensure_pr_schema(db);
		return db;
	}
	ClientResponse discord(const ClientRequest& request) {
		const auto path = request.url.substr(notify::kDiscordApiBase.size());
		if (path.ends_with("/channels") && request.method == "GET") return json_answer(200, Json::array({Json{{"id", kChannel}, {"type", 0}, {"name", "デイリーゴール"}}}));
		const std::lock_guard lock(mutex);
		sent.emplace_back(request.method + " " + path, request.body.empty() ? Json(nullptr) : lapilli::json::parse(request.body));
		return json_answer(200, Json{{"id", std::to_string(300000000000000000 + static_cast<long long>(sent.size()))}});
	}
	explicit Runtime(bool enabled) {
		tables.transaction([](settings::ConfigOps& ops) { ops.set(SettingStore::Discord, "daily_goal_channel_id", kChannel); });
		app::DailyGoalRuntimeDeps deps;
		deps.open_db = [this] { return files.open(); };
		deps.enabled = enabled;
		deps.env = &env;
		deps.config = &tables;
		deps.projects = &projects;
		deps.pull_requests = &prs;
		deps.revisor.list_local_prs = [this] {
			if (revisor_down) throw std::runtime_error("down");
			pr::LocalPr row;
			row.id = "r1";
			row.number = 7;
			row.repository = "ludiars/cc";
			row.status = "merged";
			row.check_status = "test_ok";
			row.updated_at = shared::format_iso_ms(shared::now_ms() + 60'000);
			auto other = row;
			other.id = "r2";
			other.repository = "ludiars/other";
			return std::vector<pr::LocalPr>{row, other};
		};
		deps.desk = ai.desk.get();
		deps.memoria_url = "http://127.0.0.1:1";
		deps.fetch = [](const ClientRequest&) -> ClientResponse { throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "x"); };
		deps.log = [](const std::string&) {};
		std::optional<app::DailyGoalDiscordDeps> discord_deps;
		if (enabled) {
			discord_deps = {std::make_shared<const notify::DiscordRest>(notify::DiscordRestConfig{.api_base = std::string(notify::kDiscordApiBase), .token = "token"},
								[this](const ClientRequest& request) { return discord(request); }, [](std::chrono::milliseconds) {}),
				kGuild};
		}
		runtime = std::make_unique<app::DailyGoalRuntime>(std::move(deps), std::move(discord_deps));
	}
	bool say(const std::string& id, const std::string& channel, const std::string& content, const char* type = "MESSAGE_CREATE") {
		return runtime->on_dispatch({type, Json{{"id", id}, {"guild_id", kGuild}, {"channel_id", channel}, {"content", content}, {"type", 0}, {"author", Json{{"id", kUser}}}}});
	}
	lapilli::http::ServerResponse get(const std::string& path, const std::string& method = "GET", const std::string& from = "127.0.0.1", bool public_side = false) {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.path = path;
		request.remote_address = from;
		http::RequestContext context;
		context.public_side = public_side;
		return http::handle_daily_goals(runtime->routes(), request, context).value();
	}
};

} // namespace

LAPILLI_TEST("投稿の読み取りは決まった形で 1 回だけ頼み、引用の並びを項目ごとに直す") {
	const TempDb files;
	FakeAi ai(files);
	ai.answer(Json{{"project", " Cc "}, {"goalText", ""}, {"acceptance", Json::array({"a"})}, {"permissions", Json{{"merge", true}, {"test", false}, {"service", false}, {"deploy", false}}},
		{"actioTaskIds", Json::array()}, {"quotes", Json::array({Json{{"field", "project"}, {"quote", "Cc"}}, Json{{"field", "project"}, {"quote", "後"}}, Json{{"field", "acceptance.0"}, {"quote", "a"}}})}});
	const auto read = settled([&] { return daily_goals::extract_goal(*ai.desk, "d1", "投稿の本文"); });
	LAPILLI_CHECK(read.extracted.has_value());
	LAPILLI_CHECK_EQ(read.extracted->project.value(), std::string("Cc"));
	LAPILLI_CHECK(!read.extracted->goal_text);
	LAPILLI_CHECK(read.extracted->permissions[daily_goals::kMerge]);
	LAPILLI_CHECK(same(read.extracted->quotes, Json{{"project", "Cc"}, {"acceptance.0", "a"}}, "quotes"));
	const auto& body = ai.requests.at(0);
	LAPILLI_CHECK_EQ(body.at("model").get<std::string>(), std::string("claude-sonnet-5-5"));
	const auto& schema = body.at("output_config").at("format").at("schema");
	LAPILLI_CHECK(schema.at("additionalProperties") == false);
	LAPILLI_CHECK_EQ(schema.at("required").size(), std::size_t{6});
	LAPILLI_CHECK(body.at("messages").dump().find("--- 投稿 ---") != std::string::npos);
	//応答が無ければ送り直さず、理由を返す
	const auto failed = settled([&] { return daily_goals::extract_goal(*ai.desk, "d1", "x"); });
	LAPILLI_CHECK(!failed.extracted);
	LAPILLI_CHECK_EQ(failed.error, std::string("AI の応答を受け取れませんでした。時間をおいてもう一度お試しください"));
	LAPILLI_CHECK_EQ(ai.requests.size(), std::size_t{2});
}

LAPILLI_TEST("判定も 1 回だけ頼み、切・途中で切れた答えは理由の付いた失敗にする") {
	const TempDb files;
	FakeAi ai(files);
	const daily_goals::JudgeInput input{"出荷", {"A"}, {}, 60, 60};
	ai.answer(Json{{"verdict", "behind"}, {"reason", "x"}, {"acceptance", Json::array()}});
	ai.answer(Json{{"verdict", "behind"}}, "max_tokens");
	const auto judged = settled([&] { return daily_goals::judge_progress(*ai.desk, "g:1", input); });
	LAPILLI_CHECK_EQ(judged.raw.value().at("verdict").get<std::string>(), std::string("behind"));
	LAPILLI_CHECK(ai.requests.at(0).at("output_config").at("format").at("schema").at("properties").at("acceptance").at("items").at("additionalProperties") == false);
	LAPILLI_CHECK(!settled([&] { return daily_goals::judge_progress(*ai.desk, "g:1", input); }).raw);
	const TempDb more;
	FakeAi off(more, false);
	const auto refused = daily_goals::judge_progress(*off.desk, "g:1", input).value();
	LAPILLI_CHECK(!refused.raw);
	LAPILLI_CHECK_EQ(refused.error, std::string("AI の呼び出しが切られているため、AI の処理は使えません (CONCORDIA_AI)"));
	LAPILLI_CHECK(off.requests.empty());
}

LAPILLI_TEST("旗が切なら受け口も配達も動かず、読む口だけが答える。この機械の外からは断る") {
	Runtime r(false);
	r.runtime->start();
	LAPILLI_CHECK(!r.say("300000000000000001", kChannel, kPost));
	notify::ComponentInteraction c;
	c.custom_id = "dg:stop:x";
	c.component_type = 2;
	LAPILLI_CHECK(!r.runtime->press(c));
	r.runtime->stop();
	LAPILLI_CHECK(r.sent.empty());
	const auto listed = r.get("/v1/daily-goals");
	LAPILLI_CHECK_EQ(listed.status, 200);
	LAPILLI_CHECK_EQ(listed.body, std::string(R"({"goals":[]})"));
	LAPILLI_CHECK_EQ(lapilli::http::header_value(listed.headers, "cache-control").value_or(""), std::string("no-store"));
	LAPILLI_CHECK_EQ(r.get("/v1/daily-goals", "GET", "100.64.0.9").status, 403);
	LAPILLI_CHECK_EQ(r.get("/v1/daily-goals", "GET", "127.0.0.1", true).status, 403);
	LAPILLI_CHECK_EQ(r.get("/v1/daily-goals", "POST").status, 404);
	LAPILLI_CHECK_EQ(r.get("/v1/daily-goals/g1/stop").status, 404);
	r.tables.transaction([](settings::ConfigOps& ops) { admin::set_workflow_enabled(ops, "daily_goal", false); });
	LAPILLI_CHECK_EQ(r.get("/v1/daily-goals").status, 409);
	lapilli::http::ServerRequest request;
	request.method = "GET";
	request.path = "/v1/daily-goals";
	request.remote_address = "127.0.0.1";
	LAPILLI_CHECK_EQ(http::handle_daily_goals({}, request, {}).value().status, 503);
	request.path = "/v1/daily-goalsx";
	LAPILLI_CHECK(!http::handle_daily_goals({}, request, {}));
}

LAPILLI_TEST("Gateway の投稿から登録し、本物の git と記録から証跡を集めて判定し、カードを届ける") {
	Runtime r(true);
	const auto repo = r.files.dir + "/repo";
	std::filesystem::create_directory(repo);
	git(repo, {"init", "-q"});
	git(repo, {"commit", "-q", "--allow-empty", "-m", "feat: 出荷の準備"});
	r.projects.register_project({"Cc", "Concordia", repo, std::string("LUDIARS/Cc"), "test"}, 1);
	r.projects.register_project({"Xx", "Cc", r.files.dir + "/other", std::nullopt, "test"}, 1);
	pr::UpsertInput pr;
	pr.repo_origin = "LUDIARS/Cc";
	pr.number = 3;
	pr.title = "配達";
	r.prs.upsert_from_stat(pr);
	//名前「cc」はコード Cc とプロジェクト Cc の 2 つに当たるので、1 つに決まらない
	LAPILLI_CHECK(r.say("300000000000000010", kChannel, kPost));
	auto& service = *r.runtime->routes().service;
	LAPILLI_CHECK(eventually([&] { return service.drafts.by_source("300000000000000010").has_value(); }));
	LAPILLI_CHECK(eventually([&] { return service.drafts.by_source("300000000000000010")->missing == std::vector<std::string>{"project"}; }));
	LAPILLI_CHECK(eventually([&] { return service.drafts.by_source("300000000000000010")->thread_id.has_value(); }));
	const auto thread = service.drafts.by_source("300000000000000010")->thread_id.value();
	//スレッドの親を知るまでは、よその投稿として扱う
	LAPILLI_CHECK(!r.say("300000000000000011", thread, "プロジェクト: Cc"));
	r.runtime->on_dispatch({"THREAD_CREATE", Json{{"id", thread}, {"guild_id", kGuild}, {"type", 11}, {"parent_id", kChannel}}});
	LAPILLI_CHECK(r.say("300000000000000012", thread, "プロジェクト: Cc"));
	LAPILLI_CHECK(!r.say("300000000000000013", "100000000000000079", kPost));
	LAPILLI_CHECK(eventually([&] { return !service.goals.active().empty(); }));
	const auto goal = service.goals.active().front();
	LAPILLI_CHECK_EQ(goal.project, std::string("Concordia"));
	LAPILLI_CHECK_EQ(goal.repo_path, repo);

	r.ai.answer(Json{{"verdict", "behind"}, {"reason", "まだ"}, {"acceptance", Json::array({Json{{"index", 1}, {"outlook", "at_risk"}, {"refs", Json::array()}}})}});
	//git は秒の単位で比べるので、確認は登録より前の時刻から集める
	{
		auto db = r.files.open();
		db.exec("UPDATE daily_goals SET confirmed_at = confirmed_at - 60000");
	}
	const auto check = [&] {
		const auto before = service.goals.checkpoints(goal.id).size();
		LAPILLI_CHECK_EQ(service.run_checkpoint(goal.id, shared::now_ms()), std::string("waiting"));
		LAPILLI_CHECK(eventually([&] { return service.advance_checkpoints(), service.goals.checkpoints(goal.id).size() > before; }));
		return service.goals.last_checkpoint(goal.id, false).value();
	};
	LAPILLI_CHECK_EQ(check().judgment.value().verdict, std::string("behind"));
	const auto checkpoint = service.goals.checkpoints(goal.id).at(0);
	std::vector<std::string> keys;
	for (const auto& item : checkpoint.evidence.items) keys.push_back(item.key.starts_with("commit:") ? "commit " + item.summary : item.key);
	LAPILLI_CHECK_EQ(lapilli::text::js_join(keys, " | "), std::string("commit feat: 出荷の準備 | pr:LUDIARS/Cc#3:open | pr:LUDIARS/Cc#3:review:needs_review | revisor:r1:merged:test_ok"));
	LAPILLI_CHECK(checkpoint.evidence.unavailable == std::vector<std::string>{"actio"});
	LAPILLI_CHECK(r.ai.requests.at(0).dump().find("feat: 出荷の準備") != std::string::npos);
	//読めない情報源は未取得。AI が使えなければ「判定できず」で、知らせは増えない
	r.revisor_down = true;
	std::filesystem::remove_all(repo);
	LAPILLI_CHECK_EQ(check().kind, std::string("judge_failed"));
	const auto last = service.goals.last_checkpoint(goal.id, true).value();
	LAPILLI_CHECK(last.evidence.unavailable == (std::vector<std::string>{"git", "revisor", "actio"}));
	LAPILLI_CHECK_EQ(service.alerts.by_goal(goal.id).size(), std::size_t{1});

	r.runtime->start();
	LAPILLI_CHECK(eventually([&] { return service.alerts.by_goal(goal.id).front().status != "pending"; }));
	r.runtime->stop();
	const std::lock_guard lock(r.mutex);
	const auto posted = std::any_of(r.sent.begin(), r.sent.end(), [&](const auto& row) {
		return row.first == "POST /channels/" + kChannel + "/messages" && row.second.contains("nonce") && row.second.at("content").template get<std::string>().ends_with("daily-goal-card:goal-" + goal.id);
	});
	LAPILLI_CHECK(posted);
}

LAPILLI_TEST("自由な文の読み取りを待つ間は次の投稿を始めず、答えの後に受けた順で返す。止めるときも返してから終わる") {
	Runtime r(true);
	r.projects.register_project({"Cc", "Concordia", "/w/cc", std::nullopt, "test"}, 1);
	auto& service = *r.runtime->routes().service;
	const auto replied = [&](const std::string& id) {
		const auto draft = service.drafts.by_source(id);
		return draft && draft->thread_id.has_value();
	};
	r.ai.held = true;
	r.runtime->start();
	r.say("300000000000000021", kChannel, "今日はがんばる");
	r.say("300000000000000022", kChannel, "プロジェクト: Cc");
	LAPILLI_CHECK(eventually([&] { return service.drafts.by_source("300000000000000021").has_value(); }));
	std::this_thread::sleep_for(std::chrono::milliseconds(1500));	//見に行っても、まだ
	LAPILLI_CHECK(!replied("300000000000000021") && !service.drafts.by_source("300000000000000022"));
	r.ai.held = false;	//用意した答えは無いので、読み取れなかったと返る
	LAPILLI_CHECK(eventually([&] { return replied("300000000000000022"); }));
	LAPILLI_CHECK(replied("300000000000000021"));
	r.ai.held = true;
	r.say("300000000000000023", kChannel, "明日もがんばる");
	LAPILLI_CHECK(eventually([&] { return service.drafts.by_source("300000000000000023").has_value() && r.ai.asked == 2; }));	//下書きを残してから、頼みが届くまでに少し間がある
	r.ai.desk->stop();
	r.runtime->stop();
	LAPILLI_CHECK(replied("300000000000000023"));
	LAPILLI_CHECK_EQ(r.ai.requests.size(), std::size_t{2});
}
