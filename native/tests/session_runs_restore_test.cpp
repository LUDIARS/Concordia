// Domain: session-runs
// DB を前の控えに戻しても、同じ依頼が 2 度動かないこと (spec/feature/session-runs.md 第 6 章、T4)。
// DB のファイルだけを本当に入れ替え、外の控えは残す。最後の試験は、手順の順番を乱数で変えて確かめる。
#include "session_runs_support.hpp"

#include <lapilli/fs.hpp>

#include <fstream>
#include <random>
#include <sstream>

using namespace concordia;
using namespace concordia::test;

namespace {

struct Backups {
	RunWorld& world;
	std::vector<std::string> files;
	std::size_t take() {
		world.close();
		files.push_back(world.data.dir + "/backup-" + std::to_string(files.size()));
		std::filesystem::copy_file(world.data.dir + "/cc.db", files.back());
		world.open();
		return files.size() - 1;
	}
	void restore(std::size_t index) {
		world.close();
		std::filesystem::copy_file(files.at(index), world.data.dir + "/cc.db", std::filesystem::copy_options::overwrite_existing);
		world.open();
	}
};

std::string id_of(const Answer& answer) { return answer.body.at("run").at("requestId").get<std::string>(); }
bool halted(RunWorld& w) { return w.call("GET", "/v1/session-runs/ledger").body.at("halted").get<bool>(); }

} // namespace

LAPILLI_TEST("T4 予約の前・予約の後・起動の後・実行中のどの控えに戻しても、2 回目は始まらない") {
	for (const auto* moment : {"before", "reserved", "launching", "running"}) {
		const std::string at = moment;
		RunWorld w;
		w.ready();
		Backups backups{w, {}};
		FakeProvider provider;
		FakeLauncher launcher{w, provider};
		const auto order = w.order("shot-1");
		const auto old_epoch = w.epoch();
		if (at == "before") (void)backups.take();
		const auto id = id_of(w.submit(order));
		if (at == "reserved") (void)backups.take();
		launcher.tick();
		if (at == "launching") (void)backups.take();
		FakeRunner runner{w, provider.sessions.at(0)};
		LAPILLI_CHECK_EQ(runner.claim(), std::string());
		LAPILLI_CHECK(runner.report().body.at("accepted").get<bool>());
		if (at == "running") {
			(void)backups.take();
			(void)w.submit(w.order("shot-2"));	//控えの後にも、台帳は進んでいる
		}
		LAPILLI_CHECK(!halted(w));

		backups.restore(0);
		LAPILLI_CHECK(halted(w));
		LAPILLI_CHECK(w.epoch() != old_epoch);
		if (at != "before") {
			LAPILLI_CHECK_EQ(w.state(id), std::string("unknown"));
			LAPILLI_CHECK_EQ(w.run(id).at("reason").get<std::string>(), std::string("ledger_restored"));
		}
		//止まっている間は、新しい依頼も受けない。何も記録しない
		LAPILLI_CHECK_EQ(w.submit(w.order("shot-9")).error(), std::string("ledger_halted"));
		LAPILLI_CHECK_EQ(w.submit(order).error(), std::string("stale_epoch"));
		launcher.tick();
		LAPILLI_CHECK_EQ(provider.calls, 1);
		//遅れて来た 2 つ目のセッションは、実行権を取れない
		LAPILLI_CHECK_EQ((FakeRunner{w, provider.sessions.at(0)}.claim()), std::string("stale_epoch"));
		//動いていた物の結果は、状態を変えない
		const auto late = runner.finish_status();
		LAPILLI_CHECK_EQ(late, std::string(at == "running" ? "rejected" : "unauthorized"));
		if (at != "before") LAPILLI_CHECK_EQ(w.state(id), std::string("unknown"));

		//人が片付けるまで再開できない。再開しても、古い世代のキーは動かない
		if (at != "before") {
			LAPILLI_CHECK_EQ(w.human("ledger/resume").error(), std::string("unresolved_requests"));
			LAPILLI_CHECK_EQ(w.human("requests/" + id + "/resolve", Json{{"conclusion", "succeeded"}}).status, 200);
		}
		LAPILLI_CHECK_EQ(w.human("ledger/resume").status, 200);
		LAPILLI_CHECK_EQ(w.submit(order).error(), std::string("stale_epoch"));
		launcher.tick();
		LAPILLI_CHECK_EQ(provider.calls, 1);
		LAPILLI_CHECK_EQ(w.starts.load(), 1);
		//新しい依頼は、止まっていたときに断られた同じキーで出せる
		LAPILLI_CHECK_EQ(w.submit(w.order("shot-9")).body.at("run").at("state").get<std::string>(), std::string("reserved"));
	}
}

LAPILLI_TEST("T4 終わった後の控えに戻しても、終わった結果は残り、動き直さない") {
	RunWorld w;
	w.ready();
	Backups backups{w, {}};
	FakeProvider provider;
	FakeLauncher launcher{w, provider};
	const auto order = w.order("shot-1");
	const auto id = id_of(w.submit(order));
	launcher.tick();
	FakeRunner runner{w, provider.sessions.at(0)};
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ(runner.finish_status(), std::string("accepted"));
	(void)backups.take();
	const auto lost = w.order("shot-2");
	(void)w.submit(lost);
	launcher.tick();
	backups.restore(0);
	LAPILLI_CHECK(halted(w));
	LAPILLI_CHECK_EQ(w.state(id), std::string("succeeded"));
	LAPILLI_CHECK_EQ(w.submit(order).error(), std::string("stale_epoch"));
	LAPILLI_CHECK_EQ(w.human("ledger/resume").status, 200);	//片付ける unknown は無い
	//控えの後に出した依頼は、行が無くても、古い世代なので動かない
	LAPILLI_CHECK_EQ(w.submit(lost).error(), std::string("stale_epoch"));
	LAPILLI_CHECK_EQ((FakeRunner{w, provider.sessions.at(1)}.claim()), std::string("stale_epoch"));
	launcher.tick();
	LAPILLI_CHECK_EQ(provider.calls, 2);
	LAPILLI_CHECK_EQ(w.starts.load(), 1);
}

LAPILLI_TEST("控えを取った後に台帳が進んでいなければ、戻しても止まらない") {
	RunWorld w;
	w.ready();
	Backups backups{w, {}};
	const auto id = id_of(w.submit(w.order("shot-1")));
	(void)backups.take();
	const auto epoch = w.epoch();
	backups.restore(0);
	LAPILLI_CHECK(!halted(w));
	LAPILLI_CHECK_EQ(w.epoch(), epoch);
	LAPILLI_CHECK_EQ(w.state(id), std::string("reserved"));
}

LAPILLI_TEST("外の控えが無い・古い・DB の確定の前に落ちた・台帳だけ無い、はどれも止まる側に倒す") {
	const auto write = [](const RunWorld& w, const std::string& text) { lapilli::fs::write_file_atomic(w.epoch_path(), text); };
	const auto read = [](const RunWorld& w) {
		std::ifstream in(w.epoch_path(), std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return text.str();
	};
	for (const auto* what : {"missing", "older", "crashed", "new-database"}) {
		const std::string kind = what;
		RunWorld w;
		w.ready();
		const auto before = read(w);
		const auto id = id_of(w.submit(w.order("shot-1")));
		const auto epoch = w.epoch();
		if (kind == "missing") std::filesystem::remove(w.epoch_path());
		if (kind == "older") write(w, before);
		if (kind == "crashed") {
			//控えだけが先に進んだところで落ちた形
			auto mark = Json::parse(read(w));
			mark["sequence"] = mark.at("sequence").get<std::int64_t>() + 1;
			write(w, mark.dump());
		}
		if (kind == "new-database") {
			w.close();
			std::filesystem::remove(w.data.dir + "/cc.db");
			w.open();
		}
		LAPILLI_CHECK(halted(w));
		LAPILLI_CHECK(w.epoch() != epoch);
		if (kind != "new-database") LAPILLI_CHECK_EQ(w.state(id), std::string("unknown"));
	}
	//壊れた控えは「無い」と読まない。何も許さず、書き換えもしない
	RunWorld w;
	w.ready();
	const auto order = w.order("shot-1");
	for (const auto* text : {"", "{}", "{\"schemaVersion\":1,\"counter\":-1,\"epoch\":\"e1-x\",\"sequence\":1}"}) {
		write(w, text);
		LAPILLI_CHECK_EQ(w.submit(order).error(), std::string("ledger_unavailable"));
		LAPILLI_CHECK_EQ(w.submit(order).status, 503);
		LAPILLI_CHECK_EQ(read(w), std::string(text));
	}
	LAPILLI_CHECK(!w.logs.empty());
}

LAPILLI_TEST("機械ごと戻したときは、人が届ければ止まる") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto id = id_of(w.submit(w.order("shot-1")));
	const auto epoch = w.epoch();
	const auto answer = w.human("ledger/restored");
	LAPILLI_CHECK_EQ(answer.status, 200);
	LAPILLI_CHECK(answer.body.at("ledgerEpoch").get<std::string>() != epoch);
	LAPILLI_CHECK_EQ(answer.body.at("ledgerEpoch").get<std::string>(), w.epoch());
	LAPILLI_CHECK(halted(w));
	LAPILLI_CHECK_EQ(w.state(id), std::string("unknown"));
	FakeLauncher{w, provider}.tick();
	LAPILLI_CHECK_EQ(provider.calls, 0);
	//戻したことは、ワークフローの失敗に数えない
	LAPILLI_CHECK_EQ(w.admin_view().at("workflows").at(0).at("consecutiveFailures").get<int>(), 0);
}

LAPILLI_TEST("手順の順番をどう変えても、1 つの依頼で製品が始まるのは 1 回まで") {
	int launched = 0;
	int started = 0;
	int restored = 0;
	for (unsigned seed = 1; seed <= 120; ++seed) {
		RunWorld w;
		w.ready();
		Backups backups{w, {}};
		FakeProvider provider;
		provider.sessions_per_call = 2;
		FakeLauncher launcher{w, provider};
		const auto order = w.order("shot-1");
		std::vector<std::unique_ptr<FakeRunner>> runners;
		std::vector<Json> heard;	//起動役が前に聞いた予約 (古い控えの物も出し直す)
		std::mt19937 random(seed);
		const auto pick = [&random](std::size_t size) { return static_cast<std::size_t>(random() % size); };
		(void)backups.take();
		for (int step = 0; step < 40; ++step) {
			switch (pick(15)) {
			case 0:
			case 11: (void)w.submit(order); break;
			case 1:
			case 2:
				for (const auto& row : w.reserved()) heard.push_back(row);
				break;
			case 3:
			case 4:
				if (!heard.empty()) (void)launcher.launch(FakeLauncher::ask_of(heard[pick(heard.size())]));
				break;
			case 5:
			case 12:
				if (!provider.sessions.empty()) runners.push_back(std::make_unique<FakeRunner>(FakeRunner{w, provider.sessions[pick(provider.sessions.size())]}));
				break;
			case 6:
			case 7:
			case 13:
			case 14:
				if (!runners.empty()) (void)runners[pick(runners.size())]->claim(Json::object(), pick(3) == 0);
				break;
			case 8:
				if (!runners.empty()) (void)runners[pick(runners.size())]->finish();
				break;
			case 9: w.net.now += static_cast<std::int64_t>(pick(8)) * kRunMinute; break;
			default:
				if (backups.files.size() < 3 && pick(2) == 0) (void)backups.take();
				else {
					backups.restore(pick(backups.files.size()));
					++restored;
					//人が全部片付けて、すぐ再開する (いちばん危ない場合)
					const auto shown = w.admin_view();
					for (const auto& run : shown.at("runs")) {
						if (run.at("state") == "unknown") (void)w.human("requests/" + run.at("requestId").get<std::string>() + "/resolve", Json{{"conclusion", "not_started"}});
					}
					LAPILLI_CHECK_EQ(w.human("ledger/resume").status, 200);
				}
			}
			if (w.starts > 1 || provider.calls > 1) throw lapilli::test::Failure("started twice with seed " + std::to_string(seed) + " step " + std::to_string(step));
		}
		launched += provider.calls;
		started += w.starts;
	}
	//何も起きない順番ばかりでは、確かめたことにならない
	LAPILLI_CHECK(launched > 40);
	LAPILLI_CHECK(started > 20);
	LAPILLI_CHECK(restored > 60);
}

LAPILLI_TEST("起動先の種類を足す前の表は、前の行をクラウドとして開き、ワーカーを足せる") {
	RunWorld world;
	world.ready();
	world.close();
	{
		auto db = world.data.open();
		db.exec("ALTER TABLE session_run_targets DROP COLUMN provider");
		db.exec("ALTER TABLE session_run_targets DROP COLUMN relay_worker");
		db.exec("DROP INDEX idx_session_run_requests_step");
		for (const char* column : {"evidence", "step_run", "step_node", "step_attempt"}) db.exec(std::string("ALTER TABLE session_run_requests DROP COLUMN ") + column);
	}
	world.open();
	const auto made = world.human("targets", Json{{"schemaVersion", 1}, {"id", "head-office"}, {"provider", "worker"}, {"environmentId", "concordia_worker_a"}, {"launcherSite", "site-a"}});
	LAPILLI_CHECK_EQ(made.status, 200);
	std::map<std::string, std::string> providers;
	const auto view = world.admin_view();
	for (const auto& target : view.at("targets")) providers[target.at("id").get<std::string>()] = target.at("provider").get<std::string>();
	LAPILLI_CHECK(providers == (std::map<std::string, std::string>{{"claude-a", "claude-cloud"}, {"claude-b", "claude-cloud"}, {"head-office", "worker"}}));
	LAPILLI_CHECK_EQ(view.at("workers").size(), std::size_t{0});
}
