// Domain: ana-engine
// 共通契約の素の型 (共通 IF 案 §3.1)。どれも I/O を持たない。
//   Id      [A-Za-z0-9][A-Za-z0-9._-]{0,95}
//   Name    [a-z][a-z0-9-]{0,47}
//   Subject Name をドットで 2〜4 節
//   Version 先頭ゼロなしの major.minor.patch (各 0〜65535、major は正)
//   Hash    SHA-256 の小文字 hex 64 桁 / Commit は小文字 hex 40 か 64 桁 (短縮は不可)
//   Time    UTC の YYYY-MM-DDThh:mm:ss.sssZ (実在する時刻だけ)
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::ana {

using lapilli::Json;

//この契約の版。型・状態・遷移・識別子のどれかの意味が変わったら上げる (実装指示書 §6 の「契約変更時の再検証」)
inline constexpr std::string_view kContractVersion = "1.0.0";
//整数の上限 (JS と共有できる 2^53 - 1)
inline constexpr std::int64_t kMaxSafeInteger = 9007199254740991LL;
inline constexpr std::int64_t kMaxDurationMs = 86400000LL;
inline constexpr std::size_t kMaxTextBytes = 512;

bool is_id(std::string_view text);
bool is_name(std::string_view text);
bool is_subject(std::string_view text);
bool is_hash(std::string_view text);
bool is_commit(std::string_view text);
//制御文字のない正しい UTF-8、1〜512 bytes
bool is_text(std::string_view text);
bool is_utf8(std::string_view text);
//厳格な UTC ミリ秒表記だけ (時差・桁の省略は受けない)
std::optional<std::int64_t> parse_time(std::string_view text);
std::string format_time(std::int64_t epoch_ms);

struct Version {
	std::uint16_t major = 0;
	std::uint16_t minor = 0;
	std::uint16_t patch = 0;
	auto operator<=>(const Version&) const = default;
	[[nodiscard]] std::string text() const;
};
std::optional<Version> parse_version(std::string_view text);

//検査の失敗。path は JSON の場所 ("answers[0].exec.mode")、message は人が読む理由
struct ContractError {
	std::string path;
	std::string message;
	[[nodiscard]] std::string text() const { return path.empty() ? message : path + ": " + message; }
	bool operator==(const ContractError&) const = default;
};
template <class T>
using Checked = std::expected<T, ContractError>;

//1 つの JSON の map を、知らないキー・欠け・型違いを許さずに読む
class ObjectReader {
public:
	//map でなければ error() に残す。allowed 以外のキーがあっても error()
	ObjectReader(const Json& value, std::string path, std::initializer_list<std::string_view> allowed);

	[[nodiscard]] bool ok() const { return !error_; }
	[[nodiscard]] const std::optional<ContractError>& error() const { return error_; }
	[[nodiscard]] bool has(std::string_view key) const;
	[[nodiscard]] std::string at(std::string_view key) const { return path_ + "." + std::string(key); }

	//無い・型が違うときは最初の失敗を残して空の値を返す
	const Json* member(std::string_view key);
	const Json* optional_member(std::string_view key);
	std::string id(std::string_view key);
	std::string name(std::string_view key);
	std::string subject(std::string_view key);
	std::string hash(std::string_view key);
	std::string commit(std::string_view key);
	std::string text(std::string_view key);
	std::string time(std::string_view key);
	Version version(std::string_view key);
	bool boolean(std::string_view key);
	std::int64_t integer(std::string_view key, std::int64_t min, std::int64_t max);
	std::optional<std::string> optional_id(std::string_view key);
	std::optional<std::string> optional_name(std::string_view key);
	std::optional<std::string> optional_text(std::string_view key);
	std::optional<std::string> optional_time(std::string_view key);
	std::optional<std::int64_t> optional_integer(std::string_view key, std::int64_t min, std::int64_t max);
	//列挙。values のどれかの文字列
	std::string one_of(std::string_view key, std::initializer_list<std::string_view> values);
	//配列。最大 max 件
	const Json* array(std::string_view key, std::size_t min, std::size_t max);

	void fail(std::string_view key, std::string message);
	void fail_here(std::string message);
	void adopt(const ContractError& error);

private:
	std::string string_of(std::string_view key, bool (*valid)(std::string_view), const char* expected);

	const Json* value_ = nullptr;
	std::string path_;
	std::optional<ContractError> error_;
};

std::string index_path(std::string_view path, std::size_t index);

} // namespace concordia::ana
