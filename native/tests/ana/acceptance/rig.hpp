// Domain: ana-engine
// 受入試験の台 (QA)。Cc (Engine) と提供者を分け、台帳を「ディスク」として Cc の停止をまたいで残す。
//   - FaultyStore は台帳の n 回目の取引の直前・直後で Cc を落とす。落ちた後は boot() まで何も書けない
//   - Execute が出た瞬間と、audit() を呼ぶたびに、設計の不変条件を確かめる
// Thread-safety: thread-compatible (answer() だけは複数の糸から呼んでよい)
#pragma once
#include "ana/acceptance/site.hpp"
#include "ana/engine/engine.hpp"
#include "ana/evidence/completion.hpp"
#include "ana/fixture.hpp"
#include "ana/ledger/sqlite_store.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>
#include <atomic>
#include <concepts>
#include <map>
#include <memory>
#include <set>

namespace concordia::ana::acceptance {

inline Json input(const std::string& name) { return test::fixture("../acceptance/" + name); }

//Cc のプロセスが止まったこと
struct Crash : std::runtime_error {
	Crash() : std::runtime_error("rig: Cc が止まった") {}
};
//台帳に書けないこと (Cc は動いている)
struct Outage : std::runtime_error {
	Outage() : std::runtime_error("rig: 台帳に書けない") {}
};

class FaultyStore final : public LedgerStore {
public:
	explicit FaultyStore(LedgerStore& inner) : inner_(inner) {}
	std::atomic<std::int64_t> count = 0;
	std::set<std::int64_t> die_before;	//この回の取引の直前で止まる
	std::set<std::int64_t> die_after;	//この回の取引を残した直後に止まる
	bool dead = false;
	bool outage = false;

	void transact(const std::function<void(LedgerTx&)>& body) override {
		if (dead) throw Crash();
		if (outage) throw Outage();
		const std::int64_t turn = ++count;
		if (die_before.contains(turn)) die();
		inner_.transact(body);
		if (die_after.contains(turn)) die();
	}

private:
	void die() {
		dead = true;
		throw Crash();
	}
	LedgerStore& inner_;
};

class Vault final : public DelegationVault {
public:
	std::set<std::string> people;
	std::optional<std::string> proof(const std::string& person, const Pin&, const std::string&) override {
		return people.contains(person) ? std::optional("SECRET-PROOF-" + person) : std::nullopt;
	}
};

inline const std::string kCommit(40, 'a');
inline const std::string kDigest(64, 'd');
inline const Person kNagi{"nagi", true};	//始める人
inline const Person kToki{"toki", true};	//決める人

class Rig {
public:
	explicit Rig(Json flow = input("flow-shelve"), Policy policy = {})
		: policy(std::move(policy)), flow_(std::move(flow)), disk_(lapilli::sqlite::Database::open(":memory:", memory())), store(disk_) {
		this->policy.tenant = "guild";
		vault.people = {"nagi"};
		const auto clock_of = [this] { return clock; };
		for (const char* name : {"kiln", "atlas", "mirage", "forge", "lane"}) {
			auto site = std::make_shared<Site>(input(std::string("catalog-") + name), clock_of);
			site->watch = [this](const ExecuteRequest& r, const CallAuth& a) { on_execute(r, a); };
			sites[name] = std::move(site);
		}
		sites["kiln"]->behave = [this](const ExecuteRequest& r) { return std::optional(placed(r)); };
		sites["atlas"]->behave = [this](const ExecuteRequest& r) { return std::optional(seen("atlas", r)); };
		sites["mirage"]->behave = [this](const ExecuteRequest& r) { return std::optional(seen("mirage", r)); };
		boot();
	}
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	static lapilli::sqlite::OpenOptions memory() {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		return options;
	}

	//Cc を起こし直す。提供者と台帳は残り、揮発する物 (登録簿・委譲) は作り直す
	void boot(bool keep_people = true) {
		engine.reset();
		store.dead = false;
		if (!keep_people) vault.people.clear();
		services = std::make_unique<ServiceRegistry>();
		add_service("kiln", {"bundle.shelf.place"});
		add_service("atlas", {"shelf.view.read"});
		add_service("mirage", {"shelf.mirror.read"});
		add_service("forge", {"change.code.produce"});
		add_service("lane", {"review.change.submit"});
		engine = std::make_unique<Engine>(EngineDeps{store, *services, vault,
			[this](const std::string& person, const std::string& role, const std::string& project) { return roles.contains(person + "/" + role + "/" + project); },
			gate, [this] { return clock; }, [this](std::string_view prefix) { return std::string(prefix) + "-" + std::to_string(++ids_); }, {}, {}, policy});
		engine->add_flow(parse_flow(flow_).value());
		engine->begin("rig");
	}
	void add_service(const std::string& name, std::set<std::string> subjects) {
		services->add({name, sites.at(name), std::move(subjects), {"garden"}, true});
		(void)services->refresh(name, {"guild", "garden", "c", "d", std::nullopt});
	}
	Site& kiln() { return *sites.at("kiln"); }
	Site& atlas() { return *sites.at("atlas"); }

	StartRequest request(const std::string& key = "k1", const std::string& bundle = "b1") const {
		StartRequest out;
		out.project = "garden";
		out.flow = flow_.at("flow").get<std::string>();
		out.start_key = key;
		out.person = kNagi;
		out.entity = bundle;
		out.title = "束を置く";
		if (out.flow == "change") out.inputs = {{"order", bundle}};
		else out.inputs = {{"bundle", bundle}, {"commit", kCommit}, {"digest", kDigest}, {"lot", 3}};
		return out;
	}
	Run start(const StartRequest& request) {
		auto out = engine->start(request);
		if (!out) {
			std::string why = "start: " + out.error().code + ": " + out.error().message;
			for (const auto& error : out.error().errors) why += "\n  " + error.text();
			throw lapilli::test::Failure(why);
		}
		return out->run;
	}
	std::string begin_run(const std::string& key = "k1", const std::string& bundle = "b1") { return start(request(key, bundle)).id; }

	//--- 台帳を直に読む (Cc が落ちていても読める)
	template <std::invocable<LedgerTx&> F>
	auto read(F&& f) {
		std::optional<std::invoke_result_t<F, LedgerTx&>> out;
		disk_.transact([&](LedgerTx& tx) { out.emplace(f(tx)); });
		if (!out) throw lapilli::test::Failure("台帳を読めなかった");
		return std::move(*out);
	}
	Run run(const std::string& id) {
		return read([&](LedgerTx& tx) { return ledger::run(tx, id); }).value();
	}
	std::vector<Kick> kicks(const std::string& run) {
		return read([&](LedgerTx& tx) { return ledger::kicks_of_run(tx, run); });
	}
	std::vector<Decision> cards(const std::string& run) {
		auto all = read([](LedgerTx& tx) { return ledger::open_decisions(tx); });
		std::erase_if(all, [&](const Decision& d) { return d.run != run; });
		return all;
	}
	Decision card(const std::string& run) {
		const auto open = cards(run);
		LAPILLI_CHECK_EQ(open.size(), std::size_t{1});
		return open.front();
	}
	std::vector<HistoryEntry> history(const std::string& run) {
		return read([&](LedgerTx& tx) { return tx.history(run, 0, 100000); });
	}
	std::int64_t count(const std::string& run, std::string_view kind) {
		const auto all = history(run);
		return std::ranges::count(all, kind, &HistoryEntry::kind);
	}

	AnswerOutcome answer(const Decision& d, DecisionChoice choice, const Person& person = kToki) { return engine->answer({d.id, d.rev, choice, person, {}}).outcome; }
	AnswerOutcome allow(const std::string& run) { return answer(card(run), DecisionChoice::allow); }
	void drive() {
		for (int i = 0; i < 60 && engine->drive(); ++i) {}
	}
	void pass(std::int64_t ms) {
		clock += ms;
		drive();
	}
	//人が普通に応じる 1 回り (認証し直す・許可する)
	void tend(const std::string& run_id) {
		drive();
		const auto now = run(run_id);
		if (is_terminal(now.status)) return;
		if (now.reason == "reauth") {
			vault.people.insert(now.requester);
			(void)engine->reauthenticate(run_id, {now.requester, true});
		} else if (const auto open = cards(run_id); now.status == RunStatus::waiting_person && !open.empty()) {
			(void)answer(open.front(), DecisionChoice::allow);
		}
	}
	void settle(const std::string& run_id, int rounds = 120) {
		for (int i = 0; i < rounds && !is_terminal(run(run_id).status); ++i) {
			tend(run_id);
			clock += 2500;
		}
	}

	//--- 結果の作り方
	Result placed(const ExecuteRequest& r) {
		const auto& shelf = r.args.at("bundle").get_ref<const std::string&>();
		return kiln().good(r, "placed", {{"digest", r.args.at("digest")}, {"lot", r.args.at("lot")}, {"shelf", "shelf-" + shelf}}, Effect::committed,
			{{"shelf", "shelf-" + shelf, 1, "filled"}});
	}
	Result seen(const std::string& site, const ExecuteRequest& r) {
		return sites.at(site)->good(r, "seen", {{"commit", r.args.at("commit")}, {"digest", kDigest}, {"lot", 3}});
	}

	//いつ呼んでも成り立つこと。破れていれば理由を投げる
	void audit() {
		std::string broken = std::exchange(violation_, {});
		const auto fail = [&broken](std::string why) { broken += (broken.empty() ? "" : "\n") + std::move(why); };
		for (const auto& [name, site] : sites) {
			if (site->most_committed() > 1) fail("同じ論理効果が 2 回確定した: " + name);
		}
		const auto runs = read([](LedgerTx& tx) { return ledger::recent_runs(tx, 1000); });
		const auto open = read([](LedgerTx& tx) { return ledger::open_decisions(tx); });
		std::map<std::string, int> per_step;
		for (const auto& d : open) {
			if (++per_step[d.step] > 1) fail("1 つの工程に開いた判断が 2 つ: " + d.step);
		}
		for (const auto& run : runs) {
			int moving = 0;
			std::set<std::string> replaced;	//代替の読取に替わった元の読取は数えない
			const auto all = kicks(run.id);
			for (const auto& kick : all) replaced.insert(kick.parent);
			for (const auto& kick : all) moving += (kick.waiting_to_send() || kick.unresolved()) && !replaced.contains(kick.id);
			if (moving > 1) fail("進行中の kick が 2 つ以上: " + run.id);
			if (run.cancel) cancelled_.insert(run.id);
			else if (cancelled_.contains(run.id)) fail("取消の意図が消えた: " + run.id);
			if (!is_terminal(run.status)) {
				if (closed_.contains(run.id)) fail("終端から動いた: " + run.id);
				continue;
			}
			const auto text = to_json(run).dump();
			const auto [known, fresh] = closed_.try_emplace(run.id, text);
			if (!fresh && known->second != text) fail("終端の記録が変わった: " + run.id);
			if (std::ranges::any_of(open, [&](const Decision& d) { return d.run == run.id; })) fail("終わった run に開いた判断が残った: " + run.id);
			for (const auto& [name, site] : sites) {
				for (const auto& [kick, row] : site->rows) {
					if (row.request.origin.run != run.id || row.result || name == "atlas" || name == "mirage") continue;
					fail("提供者で動いている書込があるのに run を閉じた: " + run.id + " (" + std::string(name_of(run.status)) + ") " + kick);
				}
			}
			if (run.flow == "shelve" && run.status == RunStatus::completed && kiln().commits.empty()) fail("効果が無いのに完了した: " + run.id);
		}
		if (!broken.empty()) throw lapilli::test::Failure(broken);
	}

	Policy policy;
	std::int64_t clock = 1'900'000'000'000;
	std::set<std::string> roles{"nagi/operator/garden", "toki/keeper/garden", "sora/keeper/garden", "toki/merger/garden"};
	CompletionGate gate;
	Vault vault;
	std::map<std::string, std::shared_ptr<Site>> sites;

private:
	//Execute が出た瞬間に台帳と突き合わせる (共通 IF 案 §5.2、中継案 §6.8・INV-22)
	void on_execute(const ExecuteRequest& r, const CallAuth& auth) {
		const auto fail = [this](const std::string& why) { violation_ += (violation_.empty() ? "" : "\n") + why; };
		//値は返さない
		disk_.transact([&](LedgerTx& tx) {
			const auto kick = ledger::kick(tx, r.target.kick);
			const auto run = ledger::run(tx, r.origin.run);
			if (!kick || !run) {
				fail("台帳に無い依頼を出した");
				return;
			}
			if (!sent_.insert(r.target.kick).second) fail("同じ kick を 2 回送った: " + r.target.kick);
			if (kick->observation != KickObservation::sent) fail("送信を記録する前に送った: " + r.target.kick);
			if (run->cancel) fail("取消の意図の後に新しい Execute: " + r.target.kick);
			if (run->active_kick != kick->id) fail("今の工程でない依頼を出した: " + r.target.kick);
			const auto action = services->action(r.target.pin);
			if (!action->exec.write) return;
			if (action->auth.person && !auth.subject_proof) fail("本人の委譲なしで書込を出した");
			const auto approval = r.approval_id ? ledger::approval(tx, *r.approval_id) : std::nullopt;
			const auto decision = approval ? ledger::decision(tx, approval->decision) : std::nullopt;
			if (!decision || approval->kick != r.target.kick || decision->status != DecisionStatus::consumed || decision->choice != DecisionChoice::allow ||
				decision->input_hash != r.input_hash || decision->idem != r.idem || decision->attempt != r.target.attempt || clock >= decision->expires_at) {
				fail("有効な承認の無い書込: " + r.target.kick);
				return;
			}
			const auto work = ledger::work(tx, run->work);
			if (decision->task_revision != (work->basis ? work->basis->revision : "") || decision->policy_rev != policy.rev || decision->pin != r.target.pin) {
				fail("承認の後で対象の版が変わった書込: " + r.target.kick);
			}
		});
	}

	Json flow_;
	SqliteLedgerStore disk_;
	std::atomic<std::int64_t> ids_ = 0;
	std::string violation_;
	std::set<std::string> sent_;
	std::set<std::string> cancelled_;
	std::map<std::string, std::string> closed_;

public:
	FaultyStore store;
	std::unique_ptr<ServiceRegistry> services;
	std::unique_ptr<Engine> engine;
};

} // namespace concordia::ana::acceptance
