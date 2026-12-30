// Domain: governance
// 起動の提案の実行 (TS 版 src/launch-proposals/{service,owner-ticket-launch-adapter}.ts。計画の決定 70、P9-8)。
// Cc は LLM を起動しない。実行は、本人の券を使って連合のタスク台帳へ 1 回だけ積むことを指す。積んだタスクは launched_session_id に
// "federation:<task_id>" で残す。積めなければ launch_failed と理由を残し、pending には戻さない。
// Thread-safety: thread-safe (実行は 1 本ずつ)
#pragma once
#include "federation/task_ledger.hpp"
#include "proposals/store.hpp"

#include <functional>
#include <mutex>

namespace concordia::proposals {

inline constexpr std::string_view kFederationPrefix = "federation:";

//提案から積むタスクの origin。同じ提案からは 1 件しか積まれない
std::string task_origin(const std::string& proposal_id);

struct ServicePorts {
	//台帳へ積む。返すのは task_id。だめなら例外 (その文が launch_error になる)。origin は task_origin の値
	std::function<std::string(const federation::SubmitTaskInput& input)> submit;
	//origin で積んだタスクの ID。無ければ nullopt
	std::function<std::optional<std::string>(const std::string& origin)> find_task;
	//出し手が決めた機密の段。無ければ internal
	std::function<std::optional<federation::TaskDataClass>(const std::string& source_key)> data_class;
	//提案の管制カードの ID。無ければ nullopt
	std::function<std::optional<std::string>(const std::string& kind, const std::string& source_key)> card_id;
	//プロジェクトの名前か code から、登録された code
	std::function<std::optional<std::string>(const std::string& project)> project_code;
	std::function<std::int64_t()> expire_days;
	//提案が増えた・pending を抜けたとき (管制カードの同期)。投げても提案の結果は変えない
	std::function<void()> changed;
};

struct RunOutcome {
	Json proposal;
	bool launched = false;
	bool replayed = false;
	std::optional<std::string> task_id;	//今回積んだタスク
	std::string error;	//launched でないとき
};

class Service {
public:
	Service(org::Store& store, org::Clock clock, ServicePorts ports) : store_(store), clock_(std::move(clock)), ports_(std::move(ports)) {}

	[[nodiscard]] org::Store& store() const { return store_; }
	[[nodiscard]] const org::Clock& clock() const { return clock_; }

	Created create(const Draft& draft);
	//body は { stages?, commander, target?, note?, request_id? }
	RunOutcome run(const std::string& id, const Json& body, OwnerProof proof, const std::string& issued_by = "owner");
	Json dismiss(const std::string& id, const Json* reason);
	//出し手が取り下げる。まだ台帳に積まれていなければ true
	bool withdraw(const std::string& id, const std::string& reason);
	//積む途中で止まって approved のまま残った提案を、積めていれば launched に、いなければ launch_failed (押し直せる) にする。変えた件数
	std::int64_t recover();
	std::int64_t expire();
	void changed() const;

private:
	std::string submit(const Json& proposal, const RunRequest& request, const std::string& approved_by) const;

	org::Store& store_;
	org::Clock clock_;
	ServicePorts ports_;
	std::mutex run_mutex_;
};

//本人の入口の POST を request_id ごとに 1 回だけ行う。同じ request_id には控えた最初の答えを返す (1 本ずつ)
class Once {
public:
	struct Result {
		Receipt receipt;
		bool keep = false;	//控えて、次からこの答えを返す
	};
	explicit Once(Service& service) : service_(service) {}
	Receipt run(const std::string& endpoint, const std::string& request_id, const std::function<Result()>& execute);

private:
	Service& service_;
	std::mutex mutex_;
};

//選べる実行先 (C++ 版は台帳に任せる 1 つだけ)
Json launch_targets();

} // namespace concordia::proposals
