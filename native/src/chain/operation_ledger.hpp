// Domain: service-chain
// Concordia が始めた仕事 (run) と、その中で頼んだ Execute の控え。頼む前に書き、受け取った封筒は次へ進む前に書く。
// 再起動の後は、終わっていない仕事をここから拾い、終わりを見ていない Execute の続きを ReadChain で受け取り直す。
// 資格は入れない。表は C++ 版だけの物 (chain_runs と chain_operations)。
#pragma once
#include "excubitor/service_work.hpp"

#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::chain {

void ensure_operation_ledger_schema(lapilli::sqlite::Database& db);

//終わった仕事を残す長さ
inline constexpr std::int64_t kRunRetentionMs = 30LL * 24 * 3600 * 1000;

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: now_ms は鍵の中で呼ぶので、そこから呼び返さない
class OperationLedger {
public:
	//ensure_operation_ledger_schema を済ませた接続を渡す
	OperationLedger(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms);

	// ---- 仕事 ----

	void open_run(const std::string& id, const std::string& kind, const lapilli::Json& input);
	void close_run(const std::string& id);
	//終わっていない仕事 (古い順)
	std::vector<excubitor::Work> open_runs();
	//仕事の種類。無ければ nullopt
	std::optional<std::string> kind_of(const std::string& id);

	// ---- Execute ----

	struct Operation {
		std::string kick;
		std::string run;	//ctx.chain も同じ
		std::string step;
		std::string call;	//1.1 など。仕事の中で重ならない
		lapilli::Json order = lapilli::Json::object();	//送った params
		std::int64_t accept_by = 0;
		std::int64_t deadline = 0;
		std::int64_t wait_ms = 1000;
		std::optional<lapilli::Json> envelope;	//最後に受け取った封筒の写し
		std::optional<lapilli::Json> result;	//終わったときの結論。無ければ途中
	};
	//次の call を割り当てて足す。返すのは割り当てた call
	std::string next_call(const std::string& run);
	void add(const Operation& operation);
	void save_envelope(const std::string& kick, const lapilli::Json& envelope);
	void finish(const std::string& kick, const lapilli::Json& result);
	//その段で最後に頼んだ物
	std::optional<Operation> latest(const std::string& run, const std::string& step);

	//終わってから kRunRetentionMs が過ぎた仕事を消す。消した数を返す
	std::int64_t sweep();

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	std::function<std::int64_t()> now_ms_;
};

} // namespace concordia::chain
