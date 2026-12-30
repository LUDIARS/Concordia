// Domain: ana-engine
// surface のテストの台: 一時の台帳の上に Runtime を組み、時刻を手で進める。進める糸は回さず tick() を呼ぶ。
#pragma once
#include "ana/fixture.hpp"
#include "ana/surface/runtime.hpp"
#include "ana/synthetic_provider.hpp"
#include "control_cards/schema.hpp"
#include "shared/text.hpp"

#include <lapilli/test/check.hpp>

#include <filesystem>
#include <memory>

namespace concordia::ana::test {

inline const std::string kBuildCommit = "0123456789abcdef0123456789abcdef01234567";

class TempDir {
public:
	TempDir() : path_(std::filesystem::temp_directory_path() / ("ana-surface-" + shared::random_uuid())) { std::filesystem::create_directories(path_); }
	~TempDir() {
		std::error_code ignored;
		std::filesystem::remove_all(path_, ignored);
	}
	TempDir(const TempDir&) = delete;
	TempDir& operator=(const TempDir&) = delete;
	[[nodiscard]] std::string file(const std::string& name) const { return (path_ / name).string(); }

private:
	std::filesystem::path path_;
};

inline FlowDefinition flow_of(const std::string& name) { return parse_flow(fixture(name)).value(); }

inline surface::Config surface_config(const std::string& db_path) {
	surface::Config out;
	out.tenant = "t1";
	out.db_path = db_path;
	out.db_create = true;
	out.roles = {{"owner-1", {"operator", "reviewer", "workflow-editor", "workflow-publisher"}, {"p1"}}, {"reviewer-1", {"reviewer"}, {"p1"}}, {"operator-2", {"operator"}, {"p2"}}};
	out.targets = {{"p1", {{"demo-main", "repo-demo", "example/demo", "origin", "refs/heads/main"}, "https://github.example/example/demo.git"}}};
	for (const char* name : {"surface-flow-approve", "surface-flow-ship", "flow-record-build"}) out.flows.push_back(flow_of(name));
	return out;
}

class SurfaceBench {
public:
	explicit SurfaceBench(const std::function<void(surface::Config&, surface::RuntimeDeps&)>& adjust = {}) {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		auto db = lapilli::sqlite::Database::open(dir.file("cc.db"), options);
		control_cards::ensure_schema(db);
		cards = std::make_unique<control_cards::ControlCardRepository>(std::move(db));
		provider = std::make_shared<SyntheticProvider>(fixture("catalog-conflux-record"), std::make_shared<Books>(), [this] { return clock; });
		provider->answer = [this](const ExecuteRequest& r) { return std::optional(provider->succeeded(r, "ready", {{"artifact", artifact()}, {"seq", 7}})); };
		auto config = surface_config(dir.file("ana.db"));
		surface::RuntimeDeps deps;
		deps.cards = cards.get();
		deps.web_base = "http://cc.test";
		deps.providers = {{"conflux", provider, {"build.record.register", "build.record.read"}, {"p1"}, true}};
		deps.now = [this] { return clock; };
		deps.basis = [this](const TaskRef& ref) -> std::expected<ActioBasis, BasisFailure> {
			++basis_reads;
			if (ref.task_id != "task-1") return std::unexpected(BasisFailure{BasisFailureKind::not_found, "タスクが無い"});
			return ActioBasis{{ref.tenant, ref.project, ref.task_id, task_revision, "公開の前の確かめ", {}, {{"c-1", "def-1"}}, false}, {}, {}};
		};
		if (adjust) adjust(config, deps);
		runtime = std::make_unique<surface::Runtime>(std::move(config), std::move(deps));
		runtime->take_over();
	}

	static Json artifact() {
		return {{"store", "builds"}, {"object", "a7"}, {"generation", "g1"}, {"project", "p1"}, {"variant", "win"}, {"build", "b7"}, {"commit", kBuildCommit},
			{"sha256", std::string(64, 'a')}, {"sizeBytes", 10}, {"platform", "windows"}, {"delivery", "download"}};
	}
	StartRequest request(const std::string& flow, const std::string& key = "s1") const {
		StartRequest out;
		out.project = "p1";
		out.flow = flow;
		out.start_key = key;
		out.person = {"owner-1", true};
		out.title = "b7 の公開";
		if (flow == "release-check") {
			out.entity = "b7";
			out.inputs = {{"build", "b7"}};
		}
		if (flow == "ship") {
			out.publication = runtime->config().targets.front().remote.target;
			out.inputs = {{"change", "chg-1"}, {"head", kBuildCommit}, {"pr", "pr-1"}};
		}
		if (flow == "record-build") {
			out.entity = "b7";
			out.inputs = {{"artifact", artifact()}, {"build", "b7"}, {"commit", kBuildCommit}, {"seq", 7}, {"variant", "win"}};
		}
		return out;
	}
	Run start(const std::string& flow, const std::string& key = "s1") {
		auto started = runtime->engine().start(request(flow, key));
		if (!started) {
			std::string why = started.error().code + ": " + started.error().message;
			for (const auto& e : started.error().errors) why += "\n  " + e.text();
			throw std::runtime_error(why);
		}
		return started->run;
	}
	Run run(const std::string& id) {
		std::optional<Run> out;
		runtime->read([&](LedgerTx& tx) { out = ledger::run(tx, id); });
		return out.value();
	}
	Decision decision() {
		std::vector<Decision> open;
		runtime->read([&](LedgerTx& tx) { open = ledger::open_decisions(tx); });
		LAPILLI_CHECK_EQ(open.size(), std::size_t{1});
		return open.at(0);
	}
	AnswerOutcome answer(DecisionChoice choice) {
		const auto open = decision();
		return runtime->engine().answer({open.id, open.rev, choice, {"owner-1", true}, {}}).outcome;
	}

	TempDir dir;
	std::int64_t clock = 1'800'000'000'000;
	std::string task_revision = "rev-1";
	int basis_reads = 0;
	std::unique_ptr<control_cards::ControlCardRepository> cards;
	std::shared_ptr<SyntheticProvider> provider;
	std::unique_ptr<surface::Runtime> runtime;
};

} // namespace concordia::ana::test
