// Domain: taskflow
// Actio の口の失敗の分け方 (TS 版 src/taskflow/failure.ts・actio-request-failure.ts・actio-read-retry.ts の写し)。
//   - 失敗は TS 版と同じ英語の文 (Error.message) で持ち、外へは決まった code・status・日本語の文だけを出す
//     (例外の本文・応答の本文・資格情報は出さない)
//   - 通信の失敗の分け方: 書き込み (POST / PATCH) は結果が分からない失敗、読み取り (GET) は時間切れ・形の違う応答・繋がらない
//   - 読み取りの 1 回目の失敗だけ 150ms 待って 1 回やり直す (繋がらない・時間切れ・502 / 503 / 504)
// TS 版 failure-diagnostics.ts (JS の例外の stack を縮めるログ) と failure-record.ts (セッションの記録) は写していない。
#pragma once
#include <optional>
#include <stdexcept>
#include <string>

namespace concordia::actio {

//TS 版の Error と同じく文だけを持つ失敗 (describe_failure が文で分ける)
class ActioError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct FailureDescription {
	std::string code;
	int status = 500;
	std::string message;
};

//TS 版 describeTaskflowFailure (Revisor の失敗の型は P7d で足す)
FailureDescription describe_failure(const std::string& message);

//TS 版 classifyActioRequestFailure (CC-TF-READ-01)
std::string classify_request_failure(const std::string& method, bool timed_out, bool invalid_json);

//TS 版 actioReadRetryDelay (CC-TF-READ-04)。やり直さないなら nullopt
std::optional<int> read_retry_delay(const std::string& method, const std::string& reason, int attempt, double remaining_ms,
	std::optional<int> status);

//よく使う文 (TS 版と同じ)
inline constexpr const char* kServiceUnavailable = "Actio task service unavailable";
inline constexpr const char* kLookupFailed = "Actio service lookup failed";
inline constexpr const char* kReadTimedOut = "Actio read timed out";
inline constexpr const char* kOutcomeUnknown = "Actio task request outcome unknown; reconcile using the same task identity";

//サービスとしての紐付け (binding.hpp の authMode "service") だけの失敗
inline constexpr const char* kServiceReadOnly = "Actio service binding is read-only";
inline constexpr const char* kServiceLinkRequired = "Actio service binding requires the service link";

//"Actio task request rejected (<status>)"
std::string rejected_message(int status);

} // namespace concordia::actio
