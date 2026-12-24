// Domain: ana-engine
// 運営エンジンを合成の提供者と本物の SQLite の台帳で動かす台。時刻は手で進める。
#pragma once
#include "ana/engine/engine.hpp"
#include "ana/ledger/sqlite_store.hpp"
#include "ana/fixture.hpp"
#include "ana/synthetic_provider.hpp"
#include "shared/text.hpp"

#include <lapilli/test/check.hpp>

#include <filesystem>
#include <memory>
#include <set>

namespace concordia::ana::test {

class FakeVault final : public DelegationVault {
public:
	std::set<std::string> present;	//委譲を出せる人
	std::optional<std::string> proof(const std::string& person, const Pin&, const std::string&) override {
		return present.contains(person) ? std::optional("proof-of-" + person) : std::nullopt;
	}
};

inline const std::string kCommit = "0123456789abcdef0123456789abcdef01234567";
inline Json artifact() {
	return {{"store", "builds"}, {"object", "a7"}, {"generation", "g1"}, {"project", "p1"}, {"variant", "win"}, {"build", "b7"}, {"commit", kCommit},
		{"sha256", std::string(64, 'a')}, {"sizeBytes", 10}, {"platform", "windows"}, {"delivery", "download"}};
}

class Bench {
public:
	explicit Bench(Json flow = fixture("flow-record-build"), Policy policy = {}) : flow_(std::move(flow)), policy_(std::move(policy)) {
		path_ = std::filesystem::temp_directory_path() / ("ana-bench-" + concordia::shared::random_uuid() + ".sqlite");
		std::filesystem::remove(path_);
		policy_.tenant = "t1";
		vault.present = {"mika"};
		provider = std::make_shared<SyntheticProvider>(fixture("catalog-conflux-record"), std::make_shared<Books>(), [this] { return clock; });
		provider->answer = [this](const ExecuteRequest& r) { return answer(r); };
		boot();
	}
	~Bench() {
		engine.reset();
		store.reset();
		std::error_code ignored;
		for (const char* tail : {"", "-wal", "-shm"}) std::filesystem::remove(path_.string() + tail, ignored);
	}
	Bench(const Bench&) = delete;
	Bench& operator=(const Bench&) = delete;

	//Cc だけを作り直す (提供者と台帳のファイルは残る)
	void boot() {
		engine.reset();
		store.reset();
		services = std::make_unique<ServiceRegistry>();
		services->add({"conflux", provider, {"build.record.register", "build.record.read"}, {"p1"}, true});
		LAPILLI_CHECK(!services->refresh("conflux", {"t1", "p1", "c", "d", std::nullopt}));
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		store = std::make_unique<SqliteLedgerStore>(lapilli::sqlite::Database::open(path_.string(), options));
		engine = std::make_unique<Engine>(EngineDeps{*store, *services, vault, [this](const auto& person, const auto& role, const auto&) { return roles.contains(person + ":" + role); },
			gate, [this] { return clock; }, [this](std::string_view prefix) { return std::string(prefix) + "-" + std::to_string(++ids_); }, {}, {}, policy_});
		engine->add_flow(parse_flow(flow_).value());
		engine->begin("bench");
	}

	Run start(const std::string& key = "s1", const std::string& entity = "b7") {
		StartRequest request;
		request.project = "p1";
		request.flow = flow_.at("flow").get<std::string>();
		request.start_key = key;
		request.person = {"mika", true};
		request.entity = entity;
		request.title = "b7 を登録する";
		request.inputs = {{"artifact", artifact()}, {"build", "b7"}, {"commit", kCommit}, {"seq", 7}, {"variant", "win"}};
		if (customize) customize(request);
		auto started = engine->start(request);
		if (!started) {
			std::string why = started.error().code + ": " + started.error().message;
			for (const auto& e : started.error().errors) why += "\n  " + e.text();
			throw std::runtime_error(why);
		}
		return started->run;
	}
	Run run(const std::string& id) {
		std::optional<Run> out;
		store->transact([&](LedgerTx& tx) { out = ledger::run(tx, id); });
		return out.value();
	}
	std::vector<Kick> kicks(const std::string& run) {
		std::vector<Kick> out;
		store->transact([&](LedgerTx& tx) { out = ledger::kicks_of_run(tx, run); });
		return out;
	}
	std::vector<Decision> open_decisions() {
		std::vector<Decision> out;
		store->transact([&](LedgerTx& tx) { out = ledger::open_decisions(tx); });
		return out;
	}
	Decision decision() {
		const auto open = open_decisions();
		LAPILLI_CHECK_EQ(open.size(), std::size_t{1});
		return open.at(0);
	}
	std::vector<std::string> history(const std::string& run) {
		std::vector<std::string> out;
		store->transact([&](LedgerTx& tx) {
			for (const auto& entry : tx.history(run, 0, 10000)) out.push_back(entry.kind);
		});
		return out;
	}
	std::size_t count(const std::string& run, const std::string& kind) {
		const auto all = history(run);
		return static_cast<std::size_t>(std::ranges::count(all, kind));
	}
	AnswerOutcome reply(DecisionChoice choice, const std::string& person = "mika", bool verified = true) {
		const auto d = decision();
		return engine->answer({d.id, d.rev, choice, {person, verified}, {}}).outcome;
	}
	void drive() {
		for (int i = 0; i < 50 && engine->drive(); ++i) {}
	}
	void advance(std::int64_t ms) {
		clock += ms;
		drive();
	}

	std::int64_t clock = 1'800'000'000'000;
	std::set<std::string> roles{"mika:operator", "mika:reviewer", "ren:reviewer"};
	CompletionGate gate;
	FakeVault vault;
	std::shared_ptr<SyntheticProvider> provider;
	std::unique_ptr<ServiceRegistry> services;
	std::unique_ptr<SqliteLedgerStore> store;
	std::unique_ptr<Engine> engine;
	std::function<void(StartRequest&)> customize;
	//true なら書込を受け付けるだけで終わらせない
	bool hold_writes = false;

	Result recorded(const ExecuteRequest& r) const {
		return provider->succeeded(r, "recorded", {{"artifact", r.args.at("artifact")}, {"seq", r.args.at("seq")}}, Effect::committed, {{"record", "b7", 1, "registered"}});
	}

private:
	std::optional<Result> answer(const ExecuteRequest& r) {
		if (r.target.pin.subject == "build.record.register") return hold_writes ? std::nullopt : std::optional(recorded(r));
		return provider->succeeded(r, "ready", {{"artifact", artifact()}, {"seq", 7}});
	}

	Json flow_;
	Policy policy_;
	std::filesystem::path path_;
	std::int64_t ids_ = 0;
};

} // namespace concordia::ana::test
