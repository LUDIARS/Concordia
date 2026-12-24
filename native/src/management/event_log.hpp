// Domain: management
// 変更列 (management_events) の読み書きのうち、Gen5 の送り手が使う分
// (TS 版 src/management/repository.ts と service.ts の recordInternalEvent の写し)。
// 表は TS 版 (migration 「cdgd-management」) と同じ形。無ければ同じ形で作り、あれば要る列を確かめる。
// 1 つの Database を mutex で守る (読み書きする糸は複数)。
#pragma once
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::management {

struct ManagementEvent {
	std::int64_t seq = 0;
	std::string event_key;
	std::string source;
	std::string kind;
	std::string project_code;
	std::optional<std::string> target_key;
	std::string origin;	//human / ai / system
	std::optional<std::string> parent_request_id;
	std::string summary;
	std::optional<std::string> ref_url;
	std::int64_t observed_at = 0;
	std::int64_t created_at = 0;
};

//Cc が自分で積む記録 (source = cc)
struct InternalEventInput {
	std::string event_key;
	std::string kind;
	std::string project_code;
	std::optional<std::string> target_key;
	std::string origin = "system";	//ai / system
	std::string summary;
	std::optional<std::string> ref_url;
};

//入力の形が合わない (TS 版 ManagementInputError invalid_input)
class EventInputError : public std::invalid_argument {
public:
	explicit EventInputError(const std::string& message, std::string error_code = "invalid_input")
		: std::invalid_argument(message), code(std::move(error_code)) {}
	std::string code;	//口の応答の error
};

class EventLogSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

inline constexpr std::size_t kSummaryLimit = 2000;

//TS 版 domain.ts の requireKey / requireKind / requireProject / requireText と同じ検査。前後の空白は落として返す
std::string require_key(std::string_view value, std::string_view field);
std::string require_kind(std::string_view value, std::string_view field = "kind");
std::string require_project(std::string_view value);
std::string require_text(std::string_view value, std::string_view field, std::size_t limit);

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class EventLog {
public:
	explicit EventLog(lapilli::sqlite::Database db);

	std::optional<ManagementEvent> find_by_key(const std::string& key) const;
	std::optional<ManagementEvent> latest_of_kind(const std::string& project, const std::string& source, const std::string& kind) const;
	//seq が after より大きい記録を古い順に limit 件まで
	std::vector<ManagementEvent> after(std::int64_t after_seq, int limit) const;
	std::int64_t max_seq() const;

	//Cc の記録を積む。同じ event_key があれば積まずに nullopt。形が合わなければ EventInputError
	std::optional<ManagementEvent> record_internal(const InternalEventInput& input, std::int64_t now);

private:
	mutable std::mutex mutex_;
	mutable lapilli::sqlite::Database db_;
};

} // namespace concordia::management
