// Domain: federation
// 連合リンク wire protocol v1 のうち、C++ 版の管制が扱うフレーム (TS 版 protocol.ts の写し)。
// 扱うもの: hello / welcome / error と、タスクの配布 (SPEC-FED-TASK-ASSIGN) の 7 種。
// セッションの会話の chat-* (決定 83) は C++ 版で足したもの。形と読み方は chat_frames.hpp。
// 拠点のセッション・Discord の中継・調査の中継 (event / ingress / egress / inquiry / mirror / config / activity-report) は
// Nexus へ移す側 (計画の第 1 章) なので作らない。届いたら未知の type として unknown_type で弾く (計画の決定 19)。
// 廃止フレーム usage-report は TS 版と同じく本文を読まずに捨てる。
#pragma once
#include "federation/chat_frames.hpp"
#include "federation/task_policy.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace concordia::federation {

inline constexpr int kProtocolVersion = 1;

enum class ErrorCode { AuthFailed, UnsupportedVersion, InvalidFrame, Replaced, Revoked };
std::string_view name_of(ErrorCode code);

//拠点 ID: 小文字英数とハイフン、先頭は英数、2〜64 文字
bool is_site_id(std::string_view text);

struct HelloFrame {
	std::string site_id;
	std::string token;
	std::optional<std::string> site_version;
	std::optional<std::string> platform;	//win32 / darwin
};
struct WelcomeFrame {
	std::string hq_version;
	std::int64_t pending_events = 0;
};
struct ErrorFrame {
	ErrorCode code = ErrorCode::InvalidFrame;
	std::string message;
};
struct TaskCapabilities {
	RunnerKind runner_kind = RunnerKind::Personal;
	std::vector<std::string> providers;
	std::vector<std::string> projects;
	std::vector<TaskContract> contracts;
	TaskDataClass data_class_max = TaskDataClass::Public;
};
struct TaskClaimFrame {
	std::string request_id;
	int capacity = 0;	//0〜32
	TaskCapabilities capabilities;
};
//人の権限が要る作業に付ける承認の印 (nexus-cc-intake 第 10 章)。無いのは「人の権限が要らないと見た作業」
struct TaskApproval {
	std::string card_id;	//Cc の判断カードの ID。カードの無い承認は <出所>:<ID> (1〜200)
	ApprovalScope scope = ApprovalScope::Other;
	std::string answer;	//人の返事の文 (1〜2000。JS の長さ)
	std::string approved_by;	//1〜200。管理トークンの操作なら admin-token
	std::int64_t approved_at = 0;	//epoch ms
	bool operator==(const TaskApproval&) const = default;
};
inline constexpr std::size_t kApprovalAnswerMax = 2000;
inline constexpr const char* kAdminTokenActor = "admin-token";
inline constexpr std::size_t kBriefMaxChars = 8000;	//受け手が読める依頼文の長さ
struct TaskAssignment {
	std::string assignment_id;
	std::string task_id;
	std::int64_t lease_expires_at = 0;
	TaskContract contract = TaskContract::OrgKey;
	TaskStage stage = TaskStage::Review;
	std::string project;
	std::string provider;
	TaskDataClass data_class = TaskDataClass::Internal;
	bool untrusted_input = false;
	std::string brief;	//1〜kBriefMaxChars (JS の長さ)
	std::optional<TaskApproval> approval = std::nullopt;
};
struct TaskAssignFrame {
	std::string request_id;
	std::vector<TaskAssignment> assignments;	//32 件まで
};
struct TaskHeartbeatFrame {
	std::vector<std::string> assignment_ids;	//1〜32 件
};
struct TaskLeaseEntry {
	std::string assignment_id;
	std::optional<std::int64_t> lease_expires_at;	//nullopt は打ち切り
};
struct TaskLeaseFrame {
	std::vector<TaskLeaseEntry> leases;
};
struct TaskVerdictFrame {
	std::string assignment_id;
	TaskVerdict verdict = TaskVerdict::Proceed;
	std::string reason;
};
struct TaskUsage {
	std::int64_t input_tokens = 0;
	std::int64_t output_tokens = 0;
	bool operator==(const TaskUsage&) const = default;
};
struct TaskResultFrame {
	std::string assignment_id;
	TaskOutcome outcome = TaskOutcome::Done;
	std::string summary;
	std::optional<std::string> result_url;
	std::optional<TaskUsage> usage;
};
//reason は duplicate か、ResultRejectReason の名前
struct TaskResultAckFrame {
	std::string assignment_id;
	bool accepted = false;
	std::optional<std::string> reason;
};
//廃止フレーム (本文は読まない)
struct RetiredFrame {
	std::string type;
};

using Frame = std::variant<HelloFrame, WelcomeFrame, ErrorFrame, TaskClaimFrame, TaskAssignFrame, TaskHeartbeatFrame, TaskLeaseFrame,
	TaskVerdictFrame, TaskResultFrame, TaskResultAckFrame, RetiredFrame, ChatWatchFrame, ChatUnwatchFrame, ChatSendFrame, ChatReplyFrame,
	ChatControlFrame, ChatSnapshotFrame, ChatMessagesFrame, ChatAckFrame, ChatClosedFrame,
	ChatOpenFrame, ChatOpenedFrame>;

enum class ParseFailure { InvalidFrame, UnsupportedVersion, UnknownType };
std::string_view name_of(ParseFailure reason);

struct ParseResult {
	std::optional<Frame> frame;
	ParseFailure reason = ParseFailure::InvalidFrame;
	std::string detail;	//200 字まで
	std::string type;	//読めなかったときも、種類が分かれば入る
};

ParseResult parse_frame(std::string_view text);
std::string serialize_frame(const Frame& frame);
std::string_view frame_type(const Frame& frame);

} // namespace concordia::federation
