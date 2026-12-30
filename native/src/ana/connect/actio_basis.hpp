// Domain: ana-engine
// Actio のタスクから TaskBasis (ゴール・前提・完了条件の、版を固定した写し) を作る読み口 (W09、共通 IF 案 §2.1 の 2)。
//   - 読むだけ。実行の状態・履歴を Actio に書かない。既存の WorkflowClient::get は読みながらチームを後付けする (PATCH) ので、
//     GET 以外をここで止めて使う (止めても読み取りの結果は変わらない)
//   - Actio に安定した版は無い (updatedAt は進捗でも動く)。題・説明・要件・先行タスクだけを正規化したダイジェストを版にする
//   - completionEvidence は Actio の判定が後から書く証跡の記録 (commits / prs / runs …) で、条件ではない。版にも条件にも入れない
//   - 読めない・範囲の外・一意に決まらないときは理由を返す (推測で埋めない)
#pragma once
#include "actio/binding.hpp"
#include "actio/task_client.hpp"
#include "ana/ledger/task_basis.hpp"

#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana {

struct TaskRef {
	std::string tenant;
	std::string project;	//Cc の登録のプロジェクト名
	std::string task_id;
};

struct ActioBasis {
	TaskBasis basis;
	//Criterion::definition_ref → 条件の本文。版の固定した写しとして保存するのは呼ぶ側
	std::map<std::string, std::string> definitions;
	//needs_human_mapping のとき、人に見せる元の文 (説明と要件)
	std::string unmapped_text;
};

enum class BasisFailureKind {
	invalid_reference,	//ID の形でない
	not_registered,	//Actio との対応が無い
	ambiguous,	//対応が一意に決まらない
	out_of_scope,	//持ち主・チーム・出所が範囲の外
	not_found,
	invalid_response,	//契約と違う・詳細でない応答
	unavailable,	//今は読めない (タスクが無いことの証拠ではない)
};
std::string_view name_of(BasisFailureKind value);

struct BasisFailure {
	BasisFailureKind kind = BasisFailureKind::unavailable;
	std::string message;	//人が読む理由。応答の本文は載せない
};

class ActioBasisReader {
public:
	using Bindings = std::function<std::vector<actio::Binding>(const std::optional<actio::BindingScope>&)>;

	//actio::Runtime の request() と binding_reader() を渡す
	ActioBasisReader(actio::ActioRequest request, Bindings bindings);
	std::expected<ActioBasis, BasisFailure> read(const TaskRef& ref) const;

private:
	actio::ActioRequest request_;
	Bindings bindings_;
};

//GET /api/tasks/:id の task (範囲は確認済み) → 写し。I/O なし
std::expected<ActioBasis, BasisFailure> basis_from_task(const TaskRef& ref, const Json& task);

} // namespace concordia::ana
