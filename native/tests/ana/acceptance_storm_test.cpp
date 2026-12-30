// Domain: ana-engine
// 受入 (QA): 乱数の操作列 (seed は固定)。応答の消失・遅着・逆順と重複の知らせ・停止・台帳の断・取消・回答・対象版の変更を混ぜ、
// 1 手ごとに Rig::audit の不変条件を確かめる。最後に全部をつなぎ直し、人が応じれば決着することも見る。
//   同じ論理効果の確定は 1 回以下 / 取消の意図の後に新しい Execute が無い / 承認の無い書込が無い / 終端から動かない
//   / 進行中の kick は 1 つ以下 / 開いた判断は 1 つの工程に 1 つ以下 / 動いている書込を残して閉じない
#include "ana/acceptance/rig.hpp"

#include <random>
#include <sstream>

using namespace concordia::ana;
using namespace concordia::ana::acceptance;
using C = DecisionChoice;
using R = RunStatus;
using Wire = Site::Wire;

namespace {

class Storm {
public:
	explicit Storm(std::uint32_t seed) : dice_(seed) {}

	R play() {
		auto request = rig.request();
		const auto basis = [this] { return TaskBasis{"guild", "garden", "task-9", "rev-" + std::to_string(revision_), "束を置く", {}, {{"placed", "def-1"}}, false}; };
		request.basis = basis();
		const auto run = rig.start(request);
		id_ = run.id;
		rig.kiln().behave = [this](const ExecuteRequest& r) { return roll(2) == 0 ? std::nullopt : std::optional(some_end(r)); };
		rig.atlas().behave = [this](const ExecuteRequest& r) { return roll(4) == 0 ? std::nullopt : std::optional(rig.seen("atlas", r)); };
		for (int i = 0; i < 45; ++i) {
			attempt([&] { step(request, run.work, basis); });
			rig.audit();
		}
		heal();
		for (int i = 0; i < 90 && !is_terminal(rig.run(id_).status); ++i) {
			attempt([&] {
				finish_all();
				rig.tend(id_);
				const auto now = rig.run(id_);
				if (now.status == R::paused) (void)rig.engine->resume(id_, kNagi);
				else if (now.status == R::blocked) (void)rig.engine->recheck(id_, kNagi);
			});
			rig.audit();
			rig.clock += 2500;
		}
		return rig.run(id_).status;
	}
	[[nodiscard]] const std::string& log() const { return log_; }
	Rig rig;
	std::string end_reason() { return rig.run(id_).reason + " " + rig.run(id_).message; }

private:
	std::int64_t roll(std::int64_t sides) { return std::uniform_int_distribution<std::int64_t>(0, sides - 1)(dice_); }
	template <class T>
	const T& pick(const std::vector<T>& from) { return *(from.begin() + roll(std::ssize(from))); }
	void say(const std::string& what) { log_ += what + "; "; }

	void attempt(const std::function<void()>& body) {
		try {
			body();
		} catch (const Crash&) {
			say("CRASH");
			boot();
		} catch (const Outage&) {
			say("OUTAGE");
		}
		rig.store.outage = false;
	}
	void boot() {
		for (;;) {
			try {
				return rig.boot(roll(2) == 0);
			} catch (const Crash&) {
				say("CRASH");
			}
		}
	}
	Result some_end(const ExecuteRequest& r) {
		switch (roll(12)) {
		case 0: return rig.kiln().bad(r, "bad-lot");
		case 1:
		case 2: return rig.kiln().bad(r, "shelf-busy", true);
		case 3: return rig.kiln().make(r, ExecStatus::timed_out);
		case 4: return roll(3) == 0 ? rig.kiln().bad(r, "half-placed", false, Effect::partial) : rig.placed(r);
		default: return rig.placed(r);
		}
	}
	//動いている実行を 1 つ選んで進めるか終える
	void provider_moves() {
		for (const char* name : {"kiln", "atlas"}) {
			auto& site = *rig.sites.at(name);
			std::vector<std::string> open;
			for (const auto& [kick, row] : site.rows) {
				if (!row.result) open.push_back(kick);
			}
			if (open.empty()) continue;
			const auto kick = pick(open);
			const auto& row = site.rows.at(kick);
			if (roll(3) == 0) site.progress(kick);
			else if (!row.cancel_id.empty() && roll(3) != 0) site.finish(kick, site.stopped(kick));
			else site.finish(kick, std::string(name) == "kiln" ? some_end(row.request) : rig.seen("atlas", row.request));
		}
	}
	void finish_all() {
		for (auto& [kick, row] : rig.kiln().rows) {
			if (!row.result) rig.kiln().finish(kick, row.cancel_id.empty() ? rig.placed(row.request) : rig.kiln().stopped(kick));
		}
		for (auto& [kick, row] : rig.atlas().rows) {
			if (!row.result) rig.atlas().finish(kick, rig.seen("atlas", row.request));
		}
	}
	void notice() {
		std::vector<std::pair<std::string, std::string>> known;
		for (const char* name : {"kiln", "atlas"}) {
			for (const auto& [kick, row] : rig.sites.at(name)->rows) known.emplace_back(name, kick);
		}
		if (known.empty()) return;
		const auto [name, kick] = pick(known);
		const auto& site = *rig.sites.at(name);
		const auto seq = 1 + roll(std::ssize(site.rows.at(kick).trail));
		say("notice " + kick + "/" + std::to_string(seq));
		(void)rig.engine->report_event(name, site.event(kick, seq));
	}
	void step(const StartRequest& request, const std::string& work, const std::function<TaskBasis()>& basis) {
		const auto cards = rig.read([](LedgerTx& tx) { return ledger::open_decisions(tx); });
		for (const auto& d : cards) seen_[d.key()] = d;
		const std::vector<Person> people{kToki, kToki, {"sora", true}, {"zero", true}, {"toki", false}};
		const auto what = roll(100);
		if (what < 26) {
			say("drive");
			rig.engine->drive();
		} else if (what < 42) {
			if (seen_.empty()) return;
			//今のカードか、前に見た古いカード
			auto it = seen_.begin();
			std::advance(it, roll(std::ssize(seen_)));
			const auto& d = cards.empty() || roll(4) == 0 ? it->second : cards.front();
			const auto fate = roll(40);
			const auto choice = fate == 0 ? C::request_cancel : fate < 3 ? C::deny : fate < 10 ? C::hold : C::allow;
			const auto out = rig.answer(d, choice, pick(people));
			say("answer " + d.key() + " " + std::string(name_of(choice)) + " -> " + std::string(name_of(out)));
		} else if (what < 54) {
			const auto ms = pick(std::vector<std::int64_t>{200, 1000, 3000, 8000, 35000});
			say("+" + std::to_string(ms));
			rig.clock += ms;
		} else if (what < 64) {
			say("provider");
			provider_moves();
		} else if (what < 72) {
			notice();
		} else if (what < 76) {
			auto& site = *rig.sites.at(roll(3) == 0 ? "atlas" : "kiln");
			site.wires.push_back(pick(std::vector<Wire>{Wire::reply_lost, Wire::request_lost, Wire::late, Wire::broken}));
			site.cancel_wires.push_back(pick(std::vector<Wire>{Wire::ok, Wire::request_lost, Wire::reply_lost}));
			say("bad wire");
		} else if (what < 78) {
			rig.kiln().refusals.push_back(pick(std::vector<ErrorCode>{ErrorCode::expired, ErrorCode::approval_required, ErrorCode::busy, ErrorCode::forbidden}));
			say("refusal");
		} else if (what < 81) {
			rig.kiln().deliver_late();
			rig.atlas().deliver_late();
			say("late arrives");
		} else if (what < 84) {
			auto& site = *rig.sites.at(roll(2) == 0 ? "atlas" : "kiln");
			site.online = !site.online;
			say("link");
		} else if (what < 87) {
			say("reboot");
			boot();
		} else if (what < 90) {
			rig.store.die_before.insert(rig.store.count + 1 + roll(4));
			rig.store.die_after.insert(rig.store.count + 1 + roll(4));
			say("arm crash");
		} else if (what < 91) {
			rig.store.outage = true;
			say("outage");
			if (roll(2) == 0) rig.engine->drive();
			else notice();
		} else if (what < 92) {
			say("cancel");
			(void)rig.engine->cancel(id_, kNagi, "stop");
		} else if (what < 94) {
			say("pause/resume");
			if (rig.run(id_).status == R::paused) (void)rig.engine->resume(id_, kNagi);
			else (void)rig.engine->pause(id_, kNagi);
		} else if (what < 96) {
			say("recheck");
			(void)rig.engine->recheck(id_, kNagi);
		} else if (what < 98) {
			say("sign in");
			rig.vault.people = {"nagi"};
			(void)rig.engine->reauthenticate(id_, kNagi);
		} else if (what < 99) {
			++revision_;
			say("rebase");
			rig.engine->rebase(work, basis());
		} else {
			say("start again");
			const auto again = rig.engine->start(request);
			if (again) LAPILLI_CHECK_EQ(again->run.id, id_);
		}
	}
	void heal() {
		say("HEAL");
		for (auto& [name, site] : rig.sites) {
			site->online = true;
			site->wires.clear();
			site->cancel_wires.clear();
			site->refusals.clear();
			site->deliver_late();
		}
		rig.kiln().behave = [this](const ExecuteRequest& r) { return std::optional(rig.placed(r)); };
		rig.atlas().behave = [this](const ExecuteRequest& r) { return std::optional(rig.seen("atlas", r)); };
	}

	std::mt19937 dice_;
	std::string id_;
	std::string log_;
	int revision_ = 1;
	std::map<std::string, Decision> seen_;
};

}

LAPILLI_TEST("thousands of mixed operations never break an invariant") {
	std::map<R, int> ends;
	for (std::uint32_t seed = 1; seed <= 3000; ++seed) {
		Storm storm(seed);
		try {
			const auto end = storm.play();
			++ends[end];
			if (!is_terminal(end) && end != R::blocked) throw lapilli::test::Failure("決着しない: " + std::string(name_of(end)) + " " + storm.end_reason());
			if (end == R::blocked && storm.end_reason().size() < 2) throw lapilli::test::Failure("理由の無い保留");
		} catch (const std::exception& error) {
			throw lapilli::test::Failure("seed " + std::to_string(seed) + ": " + error.what() + "\n  " + storm.log());
		}
	}
	//どの終わり方も実際に通っている
	std::ostringstream seen;
	for (const auto& [end, count] : ends) seen << name_of(end) << "=" << count << " ";
	for (const auto end : {R::completed, R::failed, R::cancelled, R::timed_out, R::blocked}) {
		if (ends[end] < 20) throw lapilli::test::Failure("偏っている: " + seen.str());
	}
}
