// Domain: session-runs
// クラウドのセッションで 1 回だけ動かす台帳の、受ける本文の形 (spec/feature/session-runs.md 第 7〜9 章)。
// 形が違えば、場所を付けた英語の 1 行を返す。知らない欄と、違う版は断る (似た値に読み替えない)。
// Thread-safety: 値と純関数だけ。
#pragma once
#include "nexus/report_body.hpp"

#include <lapilli/json.hpp>

#include <concepts>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace concordia::session_runs {

using lapilli::json::Json;

//ランナーと交わす約束の版。一字一句同じでなければ断る
inline constexpr std::string_view kContractVersion = "cc-session-run/1";

//撮影のように 1 回で終わる仕事か、health を返す常駐サービスか。合否を混ぜない
enum class Kind { OneShot, Service };
std::string_view name_of(Kind value);
std::optional<Kind> parse_kind(std::string_view text);

//この要求を出した、運営のワークフローの試行。人が直接出した要求には無い
struct WorkflowAttempt {
	std::string run;	//運営エンジンの実行
	std::string node;	//定義の工程の名前
	std::int64_t attempt = 1;	//その実行のその工程へ出した働きかけを、1 から数えた番号
};
//依頼元が出す要求
struct Submission {
	std::string idempotency_key;
	std::string ledger_epoch;	//キーを作ったときの世代
	bool owner_request = false;
	std::string workflow_id;
	std::string workflow_version;
	std::string definition_hash;
	std::string service;
	std::string operation;
	std::string profile;
	std::string target;
	std::map<std::string, Json> input;	//文字列・整数・真偽だけ
	std::optional<WorkflowAttempt> workflow_attempt;	//本文からは読まない (外から名乗らせない)。Cc の中の運営エンジンだけが入れる
};
//中身の印。キーと世代は入れない (同じキーで中身が違うことを見分けるため)。試行の番号も入れない (別の実行から同じ仕事を重ねて動かさないため)
std::string request_hash(const Submission& submission);
//入力の 1 つの値の長さ (バイト)。長い方は、登録の textKeys に書いた欄だけ
inline constexpr std::size_t kMaxInputText = 500;
inline constexpr std::size_t kMaxLongText = 16 * 1024;

Json input_json(const std::map<std::string, Json>& input);

//起動役が、起動口を呼ぶ直前に送る。縛った値を全部名乗る
struct LaunchAsk {
	std::string attempt_id;
	std::string ledger_epoch;
	std::string workflow_version;
	std::string service;
	std::string operation;
	std::string profile;
	std::string target;
	std::string request_hash;
};

enum class ReceiptResult { Accepted, Unknown, Refused };
std::string_view name_of(ReceiptResult value);
struct Receipt {
	std::string attempt_id;
	ReceiptResult result = ReceiptResult::Unknown;
	std::optional<std::string> remote_id;	//accepted のときだけ。証拠として残すだけ
	std::optional<std::string> reason;	//refused のときだけ (usage_limit・rejected・unavailable)
	std::optional<std::int64_t> blocked_until;	//usage_limit で、提供元が時刻を示したときだけ
};

struct ClaimAsk {
	std::string contract_version;
	std::string attempt_id;
	std::string ledger_epoch;
	std::string nonce;	//ランナーが始まるときに作る 256 ビットの乱数 (base64url)
	std::map<std::string, std::string> describe;	//能力
};

enum class ProductState { Starting, Ready, Degraded, Exited };
std::string_view name_of(ProductState value);
struct Health {
	std::int64_t http_status = 0;
	bool ok = false;	//応答の本文の ok。HTTP 200 でも false なら劣化
};
struct Report {
	std::string attempt_id;
	std::int64_t sequence = 0;	//1 から始めて増やす
	std::int64_t observed_at = 0;
	ProductState product = ProductState::Starting;
	std::optional<std::int64_t> pid;
	std::optional<std::int64_t> started_at;	//pid と組
	std::optional<Health> health;	//service だけ
};

enum class Outcome { Succeeded, Failed, Cancelled };
std::string_view name_of(Outcome value);
enum class Cleanup { Clean, Leftover, Unknown };
std::string_view name_of(Cleanup value);
//答えの文。人が読むための写しで、正しさもだれが書いたかも確かめていない。文か、取れなかったわけのどちらか
inline constexpr std::size_t kMaxAnswerText = 64 * 1024;
struct AnswerText {
	std::optional<std::string> text;
	std::int64_t bytes = 0;	//元のファイルの長さ
	bool cut = false;	//先頭だけ
	std::optional<std::string> problem;
};
struct Finish {
	std::string attempt_id;
	Outcome outcome = Outcome::Failed;
	bool product_started = false;
	std::optional<std::int64_t> exit_code;	//分からなければ null
	std::optional<std::string> reason;
	Cleanup cleanup = Cleanup::Unknown;
	std::optional<std::int64_t> remaining;	//調べられなければ null
	std::int64_t finished_at = 0;
	//結果を置いた GitHub の枝とコミット。人が見に行く先で、だれが書いたかの証明ではない (spec/feature/run-branch.md)
	std::optional<Json> evidence;
	std::optional<AnswerText> answer;	//結果の印には入れない (取れ方が違っても、同じ結果)
};
std::string finish_hash(const Finish& finish);

nexus::Parsed<Submission> parse_submission(std::string_view text);
nexus::Parsed<LaunchAsk> parse_launch(std::string_view text);
nexus::Parsed<Receipt> parse_receipt(std::string_view text);
nexus::Parsed<ClaimAsk> parse_claim(std::string_view text);
nexus::Parsed<Report> parse_report(std::string_view text);
nexus::Parsed<Finish> parse_finish(std::string_view text);

//body の道具で読む小さな部品 (catalog と共通)
namespace fields {
//小文字の 16 進 64 桁
std::string sha256(const Json& object, const std::string& path, const char* key);
const Json& object(const Json& parent, const std::string& path, const char* key);
//1 つの値を、名前の欄と同じ検査で読む
std::vector<std::string> tokens(const Json& parent, const std::string& path, const char* key, std::size_t max_items, std::size_t max_length);
std::map<std::string, std::string> text_map(const Json& parent, const std::string& path, const char* key, std::size_t max_items);
//read(本文) を呼び、Invalid を理由に変える
template <class T, std::invocable<const Json&> Read>
nexus::Parsed<T> parse_with(std::string_view text, std::size_t max_bytes, Read&& read) {
	try {
		return {std::forward<Read>(read)(nexus::body::parse(text, max_bytes)), {}};
	} catch (const nexus::body::Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}
} // namespace fields

} // namespace concordia::session_runs
