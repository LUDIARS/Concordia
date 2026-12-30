// Domain: worker-gate
// @covers SPEC-CC-WORKER-GATE-LOOP
// ワーカーが運んだオートループの頼み (cc-loop/1)。拠点のトークンで名乗る口と同じ答えになること、切の間は何も残らないことを確かめる。
#include "app/auto_loop_runtime.hpp"
#include "app/nexus_settings_runtime.hpp"
#include "control_cards/schema.hpp"
#include "http/loop_call.hpp"
#include "nexus_inbound_support.hpp"

#include <lapilli/test/check.hpp>

#include <memory>

using namespace concordia;
using namespace concordia::test;

namespace {

constexpr std::int64_t kStart = 1798167600000;

struct World {
	InboundSites net{kStart};
	std::unique_ptr<control_cards::ControlCardRepository> cards;
	std::unique_ptr<nexus::AnswerRepository> answers;
	std::unique_ptr<app::NexusSettingsRuntime> settings;
	std::unique_ptr<app::AutoLoopRuntime> loop;
	http::LoopCallDeps deps;
	int serial = 0;

	explicit World(bool enabled) {
		auto card_db = net.files.open();
		control_cards::ensure_schema(card_db);
		cards = std::make_unique<control_cards::ControlCardRepository>(std::move(card_db));
		auto answer_db = net.files.open();
		nexus::ensure_answer_schema(answer_db);
		answers = std::make_unique<nexus::AnswerRepository>(std::move(answer_db));
		http::RouteDeps routes;
		routes.nexus.sites = &net.sites;
		routes.nexus.cards = cards.get();
		routes.nexus.answers = answers.get();
		routes.nexus.owners = net.owners;
		routes.nexus.now_ms = [this] { return net.now; };
		routes.nexus.new_id = [this] { return "id-" + std::to_string(++serial); };
		const auto open_db = [this] { return net.files.open(); };
		const auto quiet = [](const std::string&) {};
		settings = std::make_unique<app::NexusSettingsRuntime>(app::NexusSettingsRuntimeDeps{.open_db = open_db, .enabled = true, .sso = true, .cards = cards.get(), .log = quiet});
		settings->connect(routes);
		app::AutoLoopRuntimeDeps wanted;
		wanted.open_db = open_db;
		wanted.enabled = enabled;
		wanted.settings_approved = settings->loop_approved();
		wanted.log = quiet;
		wanted.clock = {[this] { return net.now; }, [this] { return "id-" + std::to_string(++serial); }};
		loop = std::make_unique<app::AutoLoopRuntime>(std::move(wanted));
		loop->connect(routes);
		deps = {routes.auto_loop, routes.nexus_settings, routes.nexus};
	}
	session_runs::CallAnswer ask(const std::string& op, const Json& params, const std::string& site = "site-a") {
		return http::answer_loop_call(deps, site, Json{{"contract", "cc-loop/1"}, {"op", op}, {"params", params}}.dump());
	}
	Json good(const std::string& op, const Json& params, const std::string& site = "site-a") {
		const auto answer = ask(op, params, site);
		if (answer.status != 200) throw lapilli::test::Failure(op + ": " + std::to_string(answer.status) + " " + answer.body.dump());
		return answer.body;
	}
};

Json status(const Json& claims = Json::array()) {
	return Json{{"schemaVersion", 1}, {"switchedOn", true}, {"running", true}, {"stampede", false}, {"scope", "owner-personal-only"}, {"stopReasons", Json::array()}, {"projects", Json::array()},
		{"categories", Json::array()}, {"totals", Json{{"waiting", 0}, {"processing", 0}, {"humanReply", 0}, {"implementedReview", 0}, {"failed", 0}, {"timedOut", 0}}},
		{"slots", Json{{"used", 0}, {"limit", 1}}}, {"tasksState", "ready"}, {"claims", claims}};
}
Json claim(const std::string& id, const Json& check = Json{{"rulesVersion", 1}, {"result", "clear"}}) {
	return Json{{"schemaVersion", 1}, {"claimId", id}, {"reference", "actio:" + id}, {"code", "Cc"}, {"taskVersion", "v1"}, {"check", check}};
}
const Json kGrants{{"schemaVersion", 1}, {"grants", Json::array({Json{{"key", "auto_loop.enabled"}, {"value", true}}})}};

} // namespace

LAPILLI_TEST("設定・届け出・結果・カード・返事を、接続の拠点の物として受ける") {
	World w(true);
	(void)w.good("status", status());
	LAPILLI_CHECK_EQ(w.good("claim", claim("c-1")).at("reason").get<std::string>(), std::string("settings_not_approved"));
	const auto asked = w.good("settings", kGrants);
	LAPILLI_CHECK(asked.at("approved").empty());
	LAPILLI_CHECK(w.deps.settings.approval->decide("site-a", asked.at("request").at("requestId").get<std::string>(), nexus::SettingsApproval::Action::Approve, "user-a").done);
	LAPILLI_CHECK_EQ(w.good("settings", kGrants).at("approved").size(), std::size_t{1});
	LAPILLI_CHECK(w.good("claim", claim("c-1")).at("granted").get<bool>());
	//ほかの拠点には、認めた設定も届け出も効かない
	(void)w.good("status", status(), "site-b");
	LAPILLI_CHECK_EQ(w.good("claim", claim("c-2"), "site-b").at("reason").get<std::string>(), std::string("settings_not_approved"));
	const Json done{{"schemaVersion", 1}, {"results", Json::array({Json{{"claimId", "c-1"}, {"outcome", "returned"}}})}};
	LAPILLI_CHECK_EQ(w.good("results", done, "site-b").at("notHeld").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(w.good("results", done).at("recorded").get<int>(), 1);

	const Json card{{"cardId", "k-1"}, {"runId", "r-1"}, {"kind", "human_judgment"}, {"summary", "始めてよいか"}, {"projectKey", "Cc"}, {"raisedAt", "2026-12-25T03:00:00.000Z"}};
	LAPILLI_CHECK_EQ(w.good("cards", Json{{"schemaVersion", 1}, {"complete", true}, {"cards", Json::array({card})}}).at("opened").get<int>(), 1);
	w.answers->put("cc-1", "site-a", "k-1", "承認", "user-a", w.net.now, [] { return std::string("answer-1"); });
	LAPILLI_CHECK(w.good("answers", nullptr, "site-b").at("answers").empty());
	LAPILLI_CHECK_EQ(w.good("answers", nullptr).at("answers").at(0).at("answerId").get<std::string>(), std::string("answer-1"));
	LAPILLI_CHECK_EQ(w.good("ack", Json{{"answerIds", Json::array({"answer-1"})}}).at("acked").get<int>(), 1);
	LAPILLI_CHECK(w.good("claim", claim("c-3", Json{{"rulesVersion", 1}, {"result", "approved"}, {"cardId", "k-1"}})).at("granted").get<bool>());
}

LAPILLI_TEST("旗が切の間は、設定もカードも含めて全部 503 で、何も残さない") {
	World w(false);
	for (const char* op : {"status", "claim", "results", "settings", "cards", "answers", "ack", "none"}) {
		const auto answer = w.ask(op, op == std::string("status") ? status() : kGrants);
		LAPILLI_CHECK_EQ(answer.status, 503);
		LAPILLI_CHECK_EQ(answer.body.at("error").get<std::string>(), std::string("nexus_loop_disabled"));
	}
	LAPILLI_CHECK(w.deps.settings.approval->list().empty());
	LAPILLI_CHECK(!w.deps.settings.approval->loop_approved("site-a"));
}

LAPILLI_TEST("知らない op は 404、形の違う頼みは 400") {
	World w(true);
	LAPILLI_CHECK_EQ(w.ask("start", nullptr).status, 404);
	LAPILLI_CHECK_EQ(w.ask("claim", nullptr).status, 400);
	for (const char* bad : {"", "[]", "{}", R"({"contract":"cc-loop/2","op":"answers","params":null})", R"({"contract":"cc-loop/1","op":"answers"})", R"({"contract":"cc-loop/1","op":1,"params":null})",
			 R"({"contract":"cc-loop/1","op":"answers","params":null,"site":"site-b"})"}) {
		LAPILLI_CHECK_EQ(http::answer_loop_call(w.deps, "site-a", bad).status, 400);
	}
}
