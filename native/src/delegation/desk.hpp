// Domain: service-delegation
// ほかのサービスから頼まれた委託の記録 (spec/interface/delegation-service.md)。
// 頼まれるたびに、持ち主の承認を待つ提案 (proposals) を 1 件作る。承認されると、提案が連合のタスク台帳 (federation) へ 1 件積む。
// ここは、頼んだサービスと鍵 (requestKey) を提案に結び付け、提案と台帳の今から、サービスに見せる状態を作って残すだけ。承認も配分もしない。
// 表は C++ 版だけの物 (service_delegations)。依頼の本文は提案の側にだけ置く。
#pragma once
#include "federation/task_ledger.hpp"
#include "org/store.hpp"
#include "proposals/store.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::delegation {

using org::Json;

enum class State { AwaitingApproval, Queued, Running, Done, Failed, NeedsHuman, Rejected, Unknown, Dismissed, Expired, Withdrawn };
std::string_view name_of(State state);

struct Submission {
	std::string service;	//確かめた呼び出し元
	std::string request_key;
	std::string project;
	std::string title;
	std::string body;
	std::optional<std::string> reference;
	federation::TaskDataClass data_class = federation::TaskDataClass::Internal;
};

struct Outcome {
	std::string summary;
	std::optional<std::string> result_url;
	bool operator==(const Outcome&) const = default;
};

//提案と台帳から読んだ今
struct Progress {
	State state = State::AwaitingApproval;
	bool final = false;	//もう変わらない
	std::optional<std::string> reason;
	std::optional<Outcome> result;
	bool operator==(const Progress&) const = default;
};
//withdrawing: 頼んだサービスが取り下げを求めた。proposal は launch_proposals の行、task は台帳の行
Progress progress_of(const Json& proposal, const std::optional<federation::TaskView>& task, bool withdrawing);

//サービスに見せる 1 件
struct Delegation {
	std::string id;
	std::string service;
	std::string request_key;
	std::string project;
	std::string title;
	std::optional<std::string> reference;
	Progress progress;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
};

enum class Problem { invalid, project_unregistered, conflict, not_found, busy };

struct DeskPorts {
	std::function<std::int64_t()> now_ms;
	//source_key で 1 件の提案を作るか、ある物を返す
	std::function<proposals::Created(const proposals::Draft& draft)> propose;
	std::function<std::optional<Json>(const std::string& proposal_id)> proposal;
	std::function<bool(const std::string& proposal_id, const std::string& reason)> withdraw_proposal;
	std::function<std::optional<std::string>(const std::string& name)> project_code;
	std::function<std::optional<federation::TaskView>(const std::string& origin)> task;
	std::function<bool(const std::string& task_id)> withdraw_task;
	std::function<void(const Delegation& changed)> changed;	//状態が変わった。鍵を放してから呼ぶ。空でよい
};

inline constexpr std::int64_t kMaxAwaiting = 50;	//1 つのサービスの、承認を待つ委託
inline constexpr std::int64_t kUnknownFinalMs = 7LL * 24 * 3600 * 1000;	//返事の途絶えた委託を終わりとみなすまで

void ensure_schema(lapilli::sqlite::Database& db);

//Thread-safety: thread-safe (1 件ずつ)。DB と ports の失敗は例外。再入: propose・withdraw_* は鍵の中で呼ぶので、そこから submit・withdraw・sync を呼び返さない
class Desk {
public:
	//ensure_schema を済ませた接続を渡す
	Desk(lapilli::sqlite::Database db, DeskPorts ports);

	struct Submitted {
		Delegation delegation;
		bool created = false;	//初めて受けた
	};
	std::expected<Submitted, Problem> submit(const Submission& input);
	//そのサービスが頼んだ物だけ。ほかのサービスの番号は無いのと同じ
	std::optional<Delegation> find(const std::string& service, const std::string& id);
	struct Withdrawn {
		Delegation delegation;
		bool withdrawn = false;	//受け手に渡した後・もう終わっているなら false
	};
	std::expected<Withdrawn, Problem> withdraw(const std::string& service, const std::string& id, const std::string& reason);
	//終わっていない委託を、提案と台帳の今に合わせる
	void sync();

	//提案の source_key から、頼んだサービスが決めた機密の段。この窓口の提案でなければ nullopt。鍵を取らない (提案の実行の途中から呼ばれる)
	std::optional<federation::TaskDataClass> data_class(const std::string& source_key);

private:
	struct Row;
	std::optional<Row> row_of(const std::string& id);
	//今に合わせて残す。変わったら changed_ に足す
	void refresh(Row& row);
	void tell(std::vector<Delegation> changed) const;

	DeskPorts ports_;
	org::Store store_;
	std::mutex mutex_;
	std::vector<Delegation> changed_;	//鍵の中でためて、放してから知らせる
};

} // namespace concordia::delegation
