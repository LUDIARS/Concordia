// Domain: nexus-intake
// 各自の Nexus が編集ゲートと push の直前の確かめで使う事実 (計画の決定 88)。形は spec/feature/nexus-cc-gate-facts.md。
// Cc は事実だけを答える。通す・止めるの答えも、それを表す欄も持たない (判定するのは各自の Nexus)。
// フォルダの場所は出さない。リポジトリは owner/repo の小文字で見分ける。
#pragma once
#include <lapilli/json.hpp>

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::nexus {

//Revisor の登録 1 件から使う分だけ
struct RepositoryWorkflow {
	std::string repository;	//登録の値のまま
	std::optional<std::string> workflow;	//revisor か github。書いていなければ nullopt (Revisor の決まりで revisor)
};

//Revisor の登録の一覧を、その場で読む。
//画面用の写し (pr::RepositorySnapshot) は、読んだ時刻が分からず、前の値を先に返すので使わない。
//Thread-safety: thread-safe。読みに行くのは同時に 1 本だけで、ほかの呼び出しはその結果を待つ
class WorkflowRegistry {
public:
	struct Options {
		std::function<std::vector<RepositoryWorkflow>()> list;	//読めなければ throw。時間の上限は渡す側が持つ
		std::function<std::int64_t()> now_ms;
		std::int64_t reuse_ms = 5000;	//続けて聞かれたときに読み直さない間 (読めなかったときも同じ)
	};
	struct Copy {
		std::vector<RepositoryWorkflow> repositories;
		std::int64_t read_at_ms = 0;
	};
	explicit WorkflowRegistry(Options options) : options_(std::move(options)) {}

	//読めなければ最後に読めた分 (read_at_ms で古さが分かる)。1 度も読めていなければ nullopt
	std::optional<Copy> read();

private:
	Options options_;
	std::mutex mutex_;
	std::condition_variable done_;
	bool reading_ = false;
	std::optional<std::int64_t> tried_at_ms_;
	std::optional<Copy> last_;
};

struct ProjectFacts {
	std::string code;
	std::string project;
	std::optional<std::string> origin;	//登録の値のまま
	bool ddd = false;
	bool contract = false;
	bool tests = false;
	bool ontime_tests = false;
	bool conflux_flow = false;
};
struct TeamFacts {
	std::string id;
	std::vector<std::string> origins;	//登録の値のまま
	std::string settings_json;
};
struct DepartmentFacts {
	std::string id;
	std::string work_mode;	//edit か read-only
};

struct GateFactSources {
	std::optional<WorkflowRegistry::Copy> workflows;
	std::vector<ProjectFacts> projects;
	std::vector<TeamFacts> teams;
	std::vector<DepartmentFacts> departments;	//廃止していないユースケースを使う部署だけ
	std::vector<std::string> main_push_allowlist;
	std::vector<std::string> strong_impl_models;
};

//応答の本文。revision は時刻を除いた中身の SHA-256
lapilli::json::Json gate_facts_json(const GateFactSources& sources);

//PR の指し方。GitHub の PR (URL か owner/repo#番号) か、Revisor の local PR の ID
struct PrReference {
	struct Github {
		std::string origin;
		std::int64_t number = 0;
	};
	std::optional<Github> github;	//無ければ Revisor の ID
	std::string text;
};
//空・300 バイト超・制御文字と空白を含む物は nullopt
std::optional<PrReference> parse_pr_reference(const std::string& text);

//正本の状態の語 → merged / unmerged / unknown (読めなかったら nullopt を渡す)
std::string pr_merge_state(const std::optional<std::string>& status);

} // namespace concordia::nexus
