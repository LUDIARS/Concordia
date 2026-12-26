// Domain: parttimer-review-scheduling
// P9 の 17 段め (計画の決定 71「定時ジョブはリトライで」): C++ 版だけの、送り直しと結果の反映を見る。
//   受領済み・結果が遅れて届く・再起動・回数切れ・管制に届かない・材料が集まらない・同じ回を 2 度出さない
#include "admin/admin_settings.hpp"
#include "app/cron_runtime.hpp"
#include "control_cards/schema.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;

namespace {

constexpr std::int64_t kMinute = 60'000;

//日本時間の 2026-12-24 09:00 の少し前から始める。カイゼン (9:00) だけに宛先がある
struct World {
	TempDb temp;
	std::int64_t now = *shared::parse_iso_ms("2026-12-24T08:59:30+09:00");
	settings::ConfigTables tables{temp.open(), box()};
	config::MapEnv env;
	lapilli::sqlite::Database db = temp.open();
	std::unique_ptr<control_cards::ControlCardRepository> cards;
	std::vector<std::string> posts;
	std::vector<std::string> proposed;
	bool reachable = true;
	bool broken = false;	//材料が集まらない
	int built = 0;
	int serial = 0;
	std::unique_ptr<app::CronRuntime> runtime;

	World() {
		control_cards::ensure_schema(db);
		cards = std::make_unique<control_cards::ControlCardRepository>(temp.open());
		assign("kaizen-daily", "dots");
		start();
	}
	void assign(const std::string& job, const std::string& agent) {
		tables.transaction([&](settings::ConfigOps& ops) { ops.set(settings::SettingStore::Meta, "scheduler.cron_job_agent." + job, agent); });
	}
	//新しいプロセスとして起動し直す。DB だけが残る
	void start() {
		app::CronRuntimeDeps deps;
		deps.open_db = [this] { return temp.open(); };
		deps.enabled = true;
		deps.config = &tables;
		deps.env = &env;
		deps.sources.project_codes = [] { return std::vector<std::string>{"Cc"}; };
		deps.sources.kaizen_facts = [this](const cron::KaizenDay&) {
			++built;
			if (broken) throw std::runtime_error("db is busy");
			return Json{{"human_waiting", 1}};
		};
		deps.sweep_mail = [] { return Json(); };
		deps.cards = cards.get();
		deps.propose = [this](const proposals::Draft& draft) { proposed.push_back(draft.source_key); };
		deps.post = [this](const std::string& text) {
			if (reachable) posts.push_back(text);
			return reachable;
		};
		deps.now = [this] { return now; };
		deps.random = [this] {
			char out[8];
			std::snprintf(out, sizeof out, "%06x", ++serial);
			return std::string(out);
		};
		deps.log = [](const std::string&) {};
		runtime = std::make_unique<app::CronRuntime>(std::move(deps));
	}
	//1 分ごとに見回りながら進める
	void pass(std::int64_t minutes) {
		for (std::int64_t i = 0; i < minutes; ++i) {
			now += kMinute;
			runtime->tick();
		}
	}
	cron::Instructions& instructions() { return runtime->instructions(); }
	std::vector<Json> all() { return instructions().history(std::nullopt, std::nullopt, 100); }
	std::string status(const std::string& id) { return instructions().state(id)->at("status").get<std::string>(); }
	std::int64_t sends(const std::string& id) {
		for (const auto& row : all()) {
			if (row.at("id") == Json(id)) return row.at("delivery").at("sends").get<std::int64_t>();
		}
		return 0;
	}
	std::string first() {	//9:00 の指令を出す
		pass(1);
		return all().at(0).at("id").get<std::string>();
	}
	std::int64_t requeues() {
		auto stmt = db.prepare("SELECT COALESCE(SUM(count), 0) FROM agent_instruction_requeue_counts");
		return stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_int64(0); }).value_or(-1);
	}
};

const Json kDetail{{"items", {"所見"}}, {"proposals", Json::array({Json{{"title", "直す"}, {"reason", "理由"}, {"target_repo", "Cc"}, {"kind", "cloud_fix"}, {"instruction", "手順"}},
	Json{{"title", "決める"}, {"reason", "理由"}, {"target_repo", "Cc"}, {"kind", "human_judgment"}}})}};

} // namespace

LAPILLI_TEST("待ちの長さは上限の 1/6・2/6・3/6 で、受領から 30 分は待つ") {
	using cron::Next;
	const auto at = [](std::int64_t minutes) { return minutes * kMinute; };
	LAPILLI_CHECK(cron::judge({1, 0, std::nullopt}, at(30) - 1, 180) == Next::wait);
	LAPILLI_CHECK(cron::judge({1, 0, std::nullopt}, at(30), 180) == Next::resend);
	LAPILLI_CHECK(cron::judge({2, at(30), std::nullopt}, at(90) - 1, 180) == Next::wait);
	LAPILLI_CHECK(cron::judge({2, at(30), std::nullopt}, at(90), 180) == Next::resend);
	LAPILLI_CHECK(cron::judge({3, at(90), std::nullopt}, at(180) - 1, 180) == Next::wait);
	LAPILLI_CHECK(cron::judge({3, at(90), std::nullopt}, at(180), 180) == Next::give_up);
	LAPILLI_CHECK(cron::judge({1, 0, at(20)}, at(50) - 1, 180) == Next::wait);
	LAPILLI_CHECK(cron::judge({1, 0, at(20)}, at(50), 180) == Next::resend);
	LAPILLI_CHECK(cron::judge({3, at(90), at(179)}, at(200), 180) == Next::wait);
}

LAPILLI_TEST("予定の回に 1 つだけ出し、宛先の無いジョブと落ちていた間の分は出さない") {
	World world;
	const auto id = world.first();
	LAPILLI_CHECK_EQ(world.all().size(), std::size_t{1});
	const auto row = world.all().at(0);
	LAPILLI_CHECK_EQ(row.at("params").at("dedupe_key").get<std::string>(), std::string("cron:kaizen-daily:-:2026-12-24T09:00"));
	LAPILLI_CHECK_EQ(row.at("params").at("fired_at").get<std::string>(), std::string("2026-12-24T00:00:00.000Z"));
	LAPILLI_CHECK_EQ(row.at("params").at("data").at("date").get<std::string>(), std::string("2026-12-23"));
	//同じ回をもう一度登録しようとしても増えない (2 つのプロセスが動いていたとき)
	cron::NewInstruction again{"dots", "t", "b", row.at("params"), "kaizen-daily"};
	LAPILLI_CHECK(!world.instructions().register_once(again).created);
	LAPILLI_CHECK_EQ(world.instructions().register_once(again).id, id);

	//翌日の 9:00 をまたいで落ちていた。起動しても昨日の分は出さない
	world.instructions().result(id, "dots", "done", "済み", std::nullopt);
	world.pass(1);
	world.runtime->start();
	world.runtime->stop();
	world.now += 24 * 60 * kMinute;
	world.start();
	world.pass(5);
	LAPILLI_CHECK_EQ(world.all().size(), std::size_t{1});
}

LAPILLI_TEST("受け取られない指令は同じ ID のまま 3 回まで送り、使い切ったら失敗にして管制へ 1 度だけ知らせる") {
	World world;
	const auto id = world.first();
	world.pass(29);
	LAPILLI_CHECK_EQ(world.sends(id), std::int64_t{1});
	world.pass(1);
	LAPILLI_CHECK_EQ(world.sends(id), std::int64_t{2});
	world.pass(60);
	LAPILLI_CHECK_EQ(world.sends(id), std::int64_t{3});
	world.pass(89);
	LAPILLI_CHECK_EQ(world.status(id), std::string("pending"));
	LAPILLI_CHECK(world.posts.empty());
	world.reachable = false;	//使い切ったときに管制へ届かなくても、届くまで出し直す
	world.pass(3);
	LAPILLI_CHECK_EQ(world.status(id), std::string("failed"));
	world.reachable = true;
	world.pass(3);
	LAPILLI_CHECK_EQ(world.posts.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(world.posts.at(0), "❌ **カイゼン (毎朝)** — dots 宛ての指令 `" + id + "` に 3 回送っても結果が返りませんでした。この回は失敗として閉じました。");
	LAPILLI_CHECK_EQ(world.all().size(), std::size_t{1});	//代わりの指令は作らない
	LAPILLI_CHECK_EQ(world.requeues(), std::int64_t{0});	//受領されていないので、戻した件数には数えない
	LAPILLI_CHECK(world.instructions().ack(id, "dots").outcome == cron::Outcome::conflict);
	LAPILLI_CHECK(world.instructions().result(id, "dots", "done", "遅い", std::nullopt).outcome == cron::Outcome::conflict);
}

LAPILLI_TEST("受領された指令は 30 分待ってから戻し、遅れて届いた結果も受けて、反映は 1 度だけ") {
	World world;
	const auto id = world.first();
	world.pass(25);
	LAPILLI_CHECK(world.instructions().ack(id, "dots").outcome == cron::Outcome::accepted);
	world.pass(29);
	LAPILLI_CHECK_EQ(world.status(id), std::string("acked"));	//送ってから 30 分を過ぎても、受領から 30 分は待つ
	LAPILLI_CHECK_EQ(world.sends(id), std::int64_t{1});
	world.pass(2);
	LAPILLI_CHECK_EQ(world.status(id), std::string("pending"));
	LAPILLI_CHECK_EQ(world.sends(id), std::int64_t{2});
	LAPILLI_CHECK_EQ(world.requeues(), std::int64_t{1});
	//1 回めに受け取った側の結果が、戻した後に届く
	LAPILLI_CHECK(world.instructions().result(id, "dots", "done", "まとめ", kDetail).outcome == cron::Outcome::accepted);
	LAPILLI_CHECK(world.instructions().poll("dots", "pending", 20).empty());
	world.pass(200);
	LAPILLI_CHECK_EQ(world.sends(id), std::int64_t{2});
	LAPILLI_CHECK(world.instructions().result(id, "dots", "done", "まとめ", kDetail).outcome == cron::Outcome::duplicate);
	world.pass(2);
	LAPILLI_CHECK_EQ(world.posts.size(), std::size_t{1});
	LAPILLI_CHECK(world.posts.at(0).starts_with("日次カイゼン " + id + " — 実装提案 1 件・判断カード 1 件・登録失敗 0 件"));
	LAPILLI_CHECK_EQ(world.proposed.size(), std::size_t{1});
	LAPILLI_CHECK(world.proposed.at(0).ends_with("-1"));
	LAPILLI_CHECK_EQ(world.cards->list_open().size(), std::size_t{1});
	LAPILLI_CHECK_EQ(world.cards->list_open().at(0).source_kind, std::string("kaizen-proposal"));
}

LAPILLI_TEST("再起動しても送った回数と反映の残りを引き継ぎ、カードは増えない") {
	World world;
	const auto id = world.first();
	world.pass(35);
	LAPILLI_CHECK_EQ(world.sends(id), std::int64_t{2});
	world.start();	//送り直しの途中で落ちた
	world.pass(5);
	LAPILLI_CHECK_EQ(world.sends(id), std::int64_t{2});
	world.pass(52);
	LAPILLI_CHECK_EQ(world.sends(id), std::int64_t{3});
	//結果は受けたが、管制へ出す前に落ちた
	world.reachable = false;
	world.instructions().result(id, "dots", "done", "まとめ", kDetail);
	world.pass(2);
	world.reachable = true;
	world.start();
	world.pass(3);
	LAPILLI_CHECK_EQ(world.posts.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(world.cards->list_open().size(), std::size_t{1});
	for (const auto& key : world.proposed) LAPILLI_CHECK_EQ(key, world.proposed.at(0));	//同じ鍵なので、提案の表では 1 件になる
}

LAPILLI_TEST("材料が集まらなければ間を空けて 3 回まで試し、だめなら管制へ知らせる。機能を切っていた間の分は出さない") {
	World world;
	world.broken = true;
	world.pass(30);
	LAPILLI_CHECK_EQ(world.built, 3);
	LAPILLI_CHECK(world.all().empty());
	LAPILLI_CHECK_EQ(world.posts.size(), std::size_t{1});
	LAPILLI_CHECK(world.posts.at(0).find("ジョブ: kaizen-daily") != std::string::npos);

	World later;
	later.broken = true;
	later.pass(3);
	later.broken = false;
	later.pass(10);
	LAPILLI_CHECK_EQ(later.all().size(), std::size_t{1});
	LAPILLI_CHECK_EQ(later.all().at(0).at("params").at("dedupe_key").get<std::string>(), std::string("cron:kaizen-daily:-:2026-12-24T09:00"));	//遅れても元の回のまま

	World off;
	off.tables.transaction([](settings::ConfigOps& ops) { admin::set_workflow_enabled(ops, "daily", false); });
	off.pass(3);
	off.tables.transaction([](settings::ConfigOps& ops) { admin::set_workflow_enabled(ops, "daily", true); });
	off.pass(3);
	LAPILLI_CHECK(off.all().empty());
}

LAPILLI_TEST("メールの取り込みは同じ回に 1 度だけで、途中で落ちた回は「不明」にする") {
	World world;
	auto& instructions = world.instructions();
	int calls = 0;
	const auto sweep = [&] {
		++calls;
		return Json{{"sweep_status", "completed"}, {"fetched", 2}};
	};
	const auto first = instructions.mail_sweep("cron:quaestor-mail-sweep:-:a", sweep);
	const auto second = instructions.mail_sweep("cron:quaestor-mail-sweep:-:a", sweep);
	LAPILLI_CHECK_EQ(calls, 1);
	LAPILLI_CHECK(same(*second, *first, "2 度め"));
	world.db.exec("INSERT INTO cron_mail_sweeps VALUES ('b', " + std::to_string(world.now) + ", NULL)");
	LAPILLI_CHECK(!instructions.mail_sweep("b", sweep));	//まだ動いているかもしれない
	world.now += 3 * kMinute;
	LAPILLI_CHECK(same(*instructions.mail_sweep("b", sweep), Json{{"sweep_status", "unknown"}, {"failure_kind", "interrupted"}}, "途中で落ちた回"));
	LAPILLI_CHECK_EQ(calls, 1);
}

LAPILLI_TEST("旗が切なら何も出さず、指令の口も足さない") {
	World world;
	app::CronRuntimeDeps deps;
	deps.open_db = [&] { return world.temp.open(); };
	deps.config = &world.tables;
	deps.now = [&] { return world.now; };
	deps.random = [] { return std::string("aaaaaa"); };
	deps.log = [](const std::string&) {};
	app::CronRuntime off(std::move(deps));
	world.now += kMinute;
	off.tick();
	LAPILLI_CHECK(off.instructions().history(std::nullopt, std::nullopt, 10).empty());
	int passed = 0;
	auto handler = off.wrap([&](lapilli::http::ServerRequest&&, lapilli::http::Responder) { ++passed; });
	lapilli::http::ServerRequest request;
	request.method = "GET";
	request.path = "/v1/instructions";
	request.remote_address = "127.0.0.1";
	handler(lapilli::http::ServerRequest(request), lapilli::http::Responder(nullptr));
	LAPILLI_CHECK_EQ(passed, 1);
}
