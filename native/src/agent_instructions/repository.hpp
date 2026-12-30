// agent_instructions の保存と遷移 (TS 版 src/db/agent-instructions-repo.ts + src/agent-instructions/
// instruction-service.ts のうち、登録・ポーリング・ack・結果報告・状態確認・再配信)。
// 表は TS 版の移行 150 と同じ形。無ければ同じ形で作り、あれば列を確かめる (足りなければ起動しない)。
// 接続 1 本を mutex で守る (HTTP の糸・desk の振り分けの糸から呼ぶ)。判定は policy、ここは条件付き UPDATE で遷移させる。
// TS 版の出来事の通知 (muse-指令チャンネル) と 90 日の掃除は写さない (ローカル起動では受け手が DB の pending 行を見る)。
#pragma once
#include "agent_instructions/policy.hpp"

#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::agent_instructions {

class InstructionSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

void ensure_instruction_schema(lapilli::sqlite::Database& db);

//agent_instructions の 1 行 (TS 版 AgentInstructionRow)。params / result_detail は JSON 文字列のまま
struct Instruction {
	std::string id;
	std::string agent;
	std::string type;
	std::string title;
	std::string body;
	std::string params = "{}";
	std::string status = "pending";
	std::string created_at;
	std::optional<std::string> acked_at;
	std::optional<std::string> finished_at;
	std::optional<std::string> result_summary;
	std::optional<std::string> result_detail;
};

struct RegisterInput {
	std::string agent;
	std::string type;
	std::string title;
	std::string body;
	lapilli::Json params = lapilli::Json::object();
};

struct RegisterResult {
	std::string id;
	std::string status = "pending";
	std::string created_at;
	std::string dedupe_key;
};

//params.dedupe_key が同じ指令が既にあれば登録しない (desk の muse 配線の二重登録防止)
struct RegisterOnceResult {
	bool duplicate = false;
	std::string id;
	//既存があったとき、その status (failed なら再投入の判断に使う)
	std::optional<std::string> existing_status;
};

struct AckOutcome {
	enum class Kind { accepted, duplicate, conflict, not_found };
	Kind kind = Kind::not_found;
	std::string acked_at;
	//conflict のときの今の status
	std::string status;
};

struct ResultOutcome {
	enum class Kind { accepted, duplicate, conflict, not_found };
	Kind kind = Kind::not_found;
	std::string finished_at;
	std::string status;
};

struct InstructionPorts {
	//epoch ミリ秒。空なら今の時刻
	std::function<std::int64_t()> now_ms;
	//小文字 hex を返す (引数はバイト数)。空なら OpenSSL の乱数
	std::function<std::string(std::size_t bytes)> random_hex;
};

class InstructionRepository {
public:
	//ensure_instruction_schema を済ませた接続を渡す
	explicit InstructionRepository(lapilli::sqlite::Database db, InstructionPorts ports = {});

	RegisterResult register_instruction(const RegisterInput& input);
	//input.params.dedupe_key が必須 (無ければ例外)。照合と挿入は mutex の下で続けて行う
	RegisterOnceResult register_once(const RegisterInput& input);
	std::optional<Instruction> find(const std::string& id);
	std::optional<Instruction> find_by_dedupe_key(const std::string& key);
	//古い順。返す前に、30 分 result の無い acked を pending に戻す (再配信)
	std::vector<Instruction> poll(const std::string& agent, const std::string& status, std::int64_t limit);
	AckOutcome ack(const std::string& id, const std::string& agent);
	//detail は JSON オブジェクト (省略時は nullopt)。summary は保存時に 2000 文字へ切り詰める
	ResultOutcome record_result(const std::string& id, const std::string& agent, const std::string& status,
		const std::string& summary, const std::optional<lapilli::Json>& detail);
	//acked のまま 30 分を過ぎたものを pending に戻す。戻した件数
	std::int64_t requeue_stale();

private:
	std::optional<Instruction> find_locked(const std::string& id);
	RegisterResult insert_new_locked(const RegisterInput& input);
	std::int64_t requeue_stale_locked(std::int64_t now_ms);
	std::int64_t now_ms() const;
	std::string random_hex(std::size_t bytes) const;

	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	InstructionPorts ports_;
};

} // namespace concordia::agent_instructions
