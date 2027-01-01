// Domain: custom-frontend
// 個人の画面との契約 cc-front/1 (spec/feature/custom-frontend.md 第 5 章): 名前・上限・許可の形・使える操作。
// 使える操作は、操作の一覧 (interfaces/catalog) の read と write のうち AI に渡してもよい物と、ワークフローの定義を扱う物だけ。
// 「人の権限が要る」操作は、許可に書けず、名前を送られても無い物として断る。
// Thread-safety: 変えない表と純関数だけ。
#pragma once
#include "interfaces/catalog.hpp"

#include <lapilli/json.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::custom_frontend {

using lapilli::Json;

inline constexpr const char* kContract = "cc-front/1";
inline constexpr std::size_t kMaxReads = 12;	//1 回の sync で頼める数
inline constexpr std::size_t kMaxBody = std::size_t{256} * 1024;
inline constexpr std::size_t kMaxAnswer = std::size_t{256} * 1024;	//読み取り 1 つの答え
inline constexpr std::size_t kMaxPush = 4 * kMaxAnswer;	//知らせ 1 回。超えたら、残りは次の回に送る
inline constexpr double kBurst = 20;
inline constexpr double kPerSecond = 1;
inline constexpr std::int64_t kLocalFreshMs = 5'000;	//Cc の中の台帳を読む物。この間は手元の写しで答える
inline constexpr std::int64_t kRemoteFreshMs = 60'000;	//外のサービスに聞く物
inline constexpr std::int64_t kPollMs = 30'000;	//知らせの届かない画面 (Artifact) に返す、次に読むまでの間

//口の答え。HTTP と MCP のどちらにも同じ物を返す
struct Answer {
	int status = 200;
	Json body = Json::object();
};
Answer refused(int status, std::string_view error, std::string_view message = {});

enum class WorkflowVerb { list, parts, show, check, draft, drafts };

//使える操作 1 つ。listed (操作の一覧の物) か workflow (定義を扱う物) のどちらか
struct FrontOperation {
	std::string name;
	bool writes = false;
	std::int64_t fresh_ms = kRemoteFreshMs;
	const interfaces::Operation* listed = nullptr;
	std::optional<WorkflowVerb> workflow;
	std::vector<interfaces::Field> fields;
	bool by_grants = false;	//ほかの口の中身をまとめた物。答えが画面の許可で変わるので、写しも許可ごとに分ける

	[[nodiscard]] std::string grant() const;	//"cards:read"
};
const std::vector<FrontOperation>& front_operations();
const FrontOperation* find_front_operation(std::string_view name);
//画面に与えられる許可の全部 (表の順)
std::vector<std::string> front_grants();
bool is_front_grant(std::string_view text);
bool allows(const std::vector<std::string>& grants, const FrontOperation& operation);

} // namespace concordia::custom_frontend
