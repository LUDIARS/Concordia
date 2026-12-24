// Domain: ana-engine
// 共通 6 操作のメッセージ (共通 IF 案 §6)。JSON の形で組み立て・検査し、通信では決定的 CBOR に載せる。
// ここには名前だけを持つ。wire の番号は wire/registry.hpp (正本は AIFormat の protocol/service-operations.md)。
#pragma once
#include "ana/contract/catalog.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::ana {

enum class Operation : std::uint8_t { describe, execute, get_status, get_result, cancel, report_event };
std::string_view name_of(Operation value);
std::optional<Operation> parse_operation(std::string_view text);

//要求そのものへの拒否 (業務の failed ではない)。共通 IF 案 §7.4
enum class ErrorCode : std::uint8_t {
	transport_malformed,
	transport_operation_unknown,
	version_unsupported,
	unauthenticated,
	invalid_argument,
	forbidden,
	approval_required,
	origin_rejected,
	pin_mismatch,
	expired,
	idem_conflict,
	event_conflict,
	not_found,
	gone,
	stale_cancel,
	cancel_unsupported,
	precondition_failed,
	not_ready,
	busy,
	unavailable,
};
std::string_view name_of(ErrorCode value);
std::optional<ErrorCode> parse_error_code(std::string_view text);

struct Context {
	std::string tenant;
	std::string project;
	std::string chain;
	std::string call;
	std::optional<std::string> parent_call;
};
//固定した宣言
struct Pin {
	std::string service;
	std::string subject;
	Version version;
	std::int64_t revision = 1;
	std::string decl_rev;
	std::int64_t contract_version = 1;
	bool operator==(const Pin&) const = default;
};
struct Target {
	Pin pin;
	std::string kick;
	std::int64_t attempt = 1;
	bool operator==(const Target&) const = default;
};
//Cc が確定する由来
struct Origin {
	std::string by = "flow";
	std::string root;
	std::optional<std::string> parent;
	std::string run;
	std::string step;
	std::string flow;
	std::int64_t flow_rev = 1;
};
struct Snapshot {
	std::string execution;
	ExecStatus status = ExecStatus::accepted;
	std::int64_t seq = 1;
	std::int64_t observed_at = 0;
	Effect effect = Effect::none;
	bool cancel_pending = false;
	std::optional<std::string> result_id;
	bool operator==(const Snapshot&) const = default;
};
struct Problem {
	std::string kind;
	bool retryable = false;
	std::optional<std::int64_t> retry_after_ms;
};
struct EntityState {
	std::string of;
	std::string entity;
	std::int64_t revision = 1;
	std::string state;
};
//確定した結果 (不変)。成功だけ outcome・refs・entities、失敗だけ error、取消だけ cancel_id
struct Result {
	std::string id;
	std::string kick;	//origin {by:"kick", kick}
	std::int64_t attempt = 1;
	ExecStatus status = ExecStatus::succeeded;
	std::int64_t started_at = 0;
	std::int64_t finished_at = 0;
	Effect effect = Effect::none;
	std::optional<std::string> outcome;
	Json refs = Json::object();
	std::vector<EntityState> entities;
	std::optional<Problem> error;
	std::optional<std::string> cancel_id;
};

struct DescribeRequest {
	Context ctx;
	std::string service;
	std::optional<std::string> wanted_rev;
};
struct DescribeReply {
	Json catalog;
	std::string decl_rev;
};
struct ExecuteRequest {
	Context ctx;
	Target target;
	Origin origin;
	std::string idem;
	std::string input_hash;
	Json args = Json::object();
	std::int64_t accept_by = 0;
	std::int64_t deadline = 0;
	std::int64_t wait_ms = 1;
	std::optional<std::string> approval_id;
	std::optional<std::string> previous_kick;
};
struct ExecuteReply {
	Snapshot snapshot;
	std::optional<Result> result;	//終端なら必ず
};
struct GetStatusRequest {
	Context ctx;
	Target target;
	std::optional<std::string> execution;
	std::optional<std::int64_t> min_seq;
};
struct GetResultRequest {
	Context ctx;
	Target target;
	std::optional<std::string> execution;
	std::optional<std::string> result_id;
};
struct CancelRequest {
	Context ctx;
	Target target;
	std::string execution;
	std::string cancel_id;
	std::int64_t expected_seq = 1;
	std::int64_t valid_until = 0;
	std::string reason;
	std::optional<std::string> approval_id;
};
enum class CancelDisposition : std::uint8_t { requested, already_requested, already_terminal };
std::string_view name_of(CancelDisposition value);
struct CancelReply {
	CancelDisposition disposition = CancelDisposition::requested;
	Snapshot snapshot;
};
enum class EventKind : std::uint8_t { accepted, running, cancel_requested, terminal };
std::string_view name_of(EventKind value);
struct Fact {
	std::string subject;
	Json fields = Json::object();
	std::optional<EntityState> entity;
};
struct ReportEventRequest {
	Context ctx;
	Target target;
	std::string event_id;
	EventKind kind = EventKind::running;
	Snapshot snapshot;
	std::optional<Fact> fact;
	std::optional<Result> result;
};
enum class Receipt : std::uint8_t { stored, duplicate, buffered, stale };
std::string_view name_of(Receipt value);
std::optional<Receipt> parse_receipt(std::string_view text);
struct ReportEventReply {
	std::string event_id;
	Receipt receipt = Receipt::stored;
	std::int64_t through_seq = 0;
};

Json to_json(const Context& value);
Json to_json(const Pin& value);
Json to_json(const Target& value);
Json to_json(const Origin& value);
Json to_json(const Snapshot& value);
Json to_json(const Result& value);
Json to_json(const DescribeRequest& value);
Json to_json(const DescribeReply& value);
Json to_json(const ExecuteRequest& value);
Json to_json(const ExecuteReply& value);
Json to_json(const GetStatusRequest& value);
Json to_json(const GetResultRequest& value);
Json to_json(const CancelRequest& value);
Json to_json(const CancelReply& value);
Json to_json(const ReportEventRequest& value);
Json to_json(const ReportEventReply& value);

//形と、項目どうしの整合 (終端の種別ごとの必須・禁止、acceptBy ≤ deadline、通知の種別と状態の対応など) を確かめて読む
Checked<Context> parse_context(const Json& value, const std::string& path);
Checked<Pin> parse_pin(const Json& value, const std::string& path);
Checked<Target> parse_target(const Json& value, const std::string& path);
Checked<Origin> parse_origin(const Json& value, const std::string& path);
Checked<Snapshot> parse_snapshot(const Json& value, const std::string& path);
Checked<Result> parse_result(const Json& value, const std::string& path);
Checked<DescribeRequest> parse_describe_request(const Json& value);
Checked<DescribeReply> parse_describe_reply(const Json& value);
Checked<ExecuteRequest> parse_execute_request(const Json& value);
Checked<ExecuteReply> parse_execute_reply(const Json& value);
Checked<GetStatusRequest> parse_get_status_request(const Json& value);
Checked<Snapshot> parse_get_status_reply(const Json& value);
Checked<GetResultRequest> parse_get_result_request(const Json& value);
Checked<ExecuteReply> parse_get_result_reply(const Json& value);
Checked<CancelRequest> parse_cancel_request(const Json& value);
Checked<CancelReply> parse_cancel_reply(const Json& value);
Checked<ReportEventRequest> parse_report_event_request(const Json& value);
Checked<ReportEventReply> parse_report_event_reply(const Json& value);

//確定した結果が、頼んだ kick と snapshot と宣言に合うか。合わなければ理由 (結果は使わず人に渡す)
std::optional<ContractError> check_result(const Result& result, const Snapshot& snapshot, const Target& target, const Action& action);

//inputHash = tenant・project・依頼者・実行主体・run・工程・pin・args の決定的 CBOR の SHA-256 (共通 IF 案 §7.2)。
//kick・試行番号・時刻・通信 ID・資格値は含めない
struct InputIdentity {
	std::string tenant;
	std::string project;
	std::string requester;	//依頼サービスの安定 ID
	std::string subject_ref;	//実行主体の安定 ID (人のいない処理は "service")
	std::string run;
	std::string step;
	Pin pin;
	Json args = Json::object();
};
Checked<std::string> input_hash(const InputIdentity& input);

} // namespace concordia::ana
