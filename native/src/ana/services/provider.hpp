// Domain: ana-engine
// 提供者へ話す口 (共通 6 操作のうち Cc が出す 5 つ)。通信 (wire/) と、既存の入口を写す内蔵の提供者 (evidence/・connect/) が実装する。
// 約束:
//   - 応答が無い・切れた・待ち切れたは CallFailure::unreachable。業務の失敗にも「届いていない」にも読み替えない
//   - 提供者が要求を拒んだら CallFailure::refused と ErrorCode。認証済みの相手の応答だけを refused にする
//   - 呼び出しは待つ (取引の外から呼ぶ)。複数の糸から呼ばれてよい
#pragma once
#include "ana/contract/messages.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana {

//応答が途中で伝えた下位の呼び出し (共通 IF 案 §9)。資格・本文は載せない
struct TraceCall {
	std::string call;
	std::optional<std::string> parent_call;
	std::string from;
	std::string to;
	std::string operation;
	std::optional<std::string> subject;
	std::optional<std::string> resource;
	bool observed = false;
	bool error = false;
	std::optional<std::uint16_t> code;	//error のときの番号
	std::string summary;
	std::optional<std::string> ref;
	bool redacted = false;
};

struct CallFailure {
	enum class Kind : std::uint8_t { unreachable, refused };
	Kind kind = Kind::unreachable;
	ErrorCode code = ErrorCode::unavailable;	//refused のときだけ意味を持つ
	bool retryable = false;
	std::string message;	//表示用。分岐に使わない
	std::vector<TraceCall> trace;
};

template <class T>
struct Replied {
	T data;
	std::string chain_state = "complete";
	std::vector<TraceCall> trace;
};
template <class T>
using CallResult = std::expected<Replied<T>, CallFailure>;

//要求ごとに付ける資格。値は揮発で、台帳・ログ・トレースに残さない
struct CallAuth {
	//人由来の操作に付ける、その区間だけの委譲。無ければ人のいない処理
	std::optional<std::string> subject_proof;
};

class ProviderClient {
public:
	virtual ~ProviderClient() = default;
	virtual CallResult<DescribeReply> describe(const DescribeRequest& request, const CallAuth& auth) = 0;
	virtual CallResult<ExecuteReply> execute(const ExecuteRequest& request, const CallAuth& auth) = 0;
	virtual CallResult<Snapshot> get_status(const GetStatusRequest& request, const CallAuth& auth) = 0;
	virtual CallResult<ExecuteReply> get_result(const GetResultRequest& request, const CallAuth& auth) = 0;
	virtual CallResult<CancelReply> cancel(const CancelRequest& request, const CallAuth& auth) = 0;
	//受付の台帳が再起動・複製をまたいで同じか。false なら NOT_FOUND を「受け付けられていない」の証拠にしない (提案 C5)
	[[nodiscard]] virtual bool durable_ledger() const = 0;
};

} // namespace concordia::ana
