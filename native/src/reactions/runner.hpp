// Domain: chat-platforms
// リアクション 1 つを「指示」として扱う (TS 版 src/platform/reaction-workflow.ts の ReactionWorkflowRunner・reaction-workflow-{plan,skill,pr}.ts の写し。
// 計画の決定 71)。割り当て・予約・権限・二重の抑えの順と、AI へ渡す文は TS 版と同じ。
// TS 版との違い: C++ 版の Cc はセッションを持たず、手元で LLM も PowerShell も動かさない。
//   - TS 版の inject と headless は、どちらも連合のタスク台帳へ積む (headless の文で)。対象の投稿は他人の文なので「外から来た入力」の印を付ける
//   - セッションへの返事 (👍 👎)・Enter・チャンネルの改名・セッションの PR の提出・PowerShell は、行わずに理由を返す
// Thread-safety: handle は 1 本の糸から呼ぶ
#pragma once
#include "reactions/entries.hpp"
#include "staff/roles.hpp"

#include <cstdint>
#include <map>

namespace concordia::reactions {

struct Input {
	std::string dedupe_key;	//投稿の ID
	std::string emoji;
	std::string user_id;
	std::string message;	//対象の投稿の本文
	std::string author;
	std::optional<std::string> project;	//投稿のあったスレッドのプロジェクト (code)
	bool session = false;	//TS 版が作ったセッションのスレッドか
};

//台帳に積む 1 件
struct Order {
	std::string action;
	std::string project;
	std::string prompt;
	std::string model;	//モデルの別名 (目安)
	std::string cwd;	//repo・memoria・castra・パス
};

struct Skill {
	std::string path;
	std::optional<std::string> body;
};

struct PrList {
	bool ok = false;
	std::string markdown;	//空なら detail
	std::string detail;
};

struct Ports {
	std::function<bool()> enabled;
	std::function<Json()> entries;	//割り当ての表
	std::function<Json()> overrides;	//{絵文字: 操作}
	std::function<Json()> policies;
	std::function<bool(const std::string& user_id, staff::StaffCapability capability)> has_capability;
	std::function<std::optional<Skill>(const std::string& name)> skill;
	std::function<std::optional<std::string>(const std::string& name)> project_of;	//名前・パスから登録済みの code
	std::function<bool(const std::string& project)> domain_review;	//ドメインレビューを行うプロジェクトか
	std::function<PrList(const std::optional<std::string>& project)> list_prs;	//無ければ使えない構成
	std::function<std::string(const Order& order)> submit;	//タスクの ID。積めなければ例外
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
};

struct Reply {
	std::string action;
	bool ok = false;
	std::string text;
};
struct Callbacks {
	std::function<void(const std::string& action)> accepted;	//受け付けた (高々 1 度)
	std::function<void(const Reply& reply)> replied;
};

class Runner {
public:
	explicit Runner(Ports ports) : ports_(std::move(ports)) {}
	void handle(const Input& input, const Callbacks& callbacks);

private:
	bool first_within(const std::string& key);	//5 分の内に同じ物が無ければ覚えて true
	void dispatch(const Order& order, const Input& input, const Callbacks& callbacks);
	void run_prompt(const Json& entry, const Input& input, const Callbacks& callbacks);
	Ports ports_;
	std::map<std::string, std::int64_t> fired_;	//秒
};

//スキルの割り当てを実行の文にする。本文が無ければ nullopt
std::optional<std::string> skill_prompt(const Json& entry, const Skill& skill, const Input& input);
std::string frame_message(const std::string& author, const std::string& message);

} // namespace concordia::reactions
