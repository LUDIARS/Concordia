// Domain: ana-engine
// Actio のタスクの本文 (Markdown の自由文) から、前提と完了条件を項目に分ける純関数。
// Actio に「前提」「完了条件」の列は無く、requirements (要件) は文字列 1 本。書き手は 3 種類ある (Actio cac04e4d で確認):
//   - Pf の仕様の取り込み: "- 受入条件" の列と "前提: …" "事後条件: …" の行
//   - チャットの受付: "- 完了条件" の列と "確認理由: …"
//   - 人の手入力・仕様修正の指摘: 決まった形は無い
// 項目の境目が書き手の形から一意に決まるときだけ分け、そうでなければ ambiguous にして人に渡す (推測しない)。
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace concordia::ana {

struct TaskConditions {
	std::vector<std::string> preconditions;
	std::vector<std::string> criteria;
	bool ambiguous = false;	//どこまでが 1 項目か、条件なのかを決められない文がある
};

//改行・行末の空白・前後の空行・チェック欄の印を揃える (印の付け外しは進捗で、条件の変更ではない)
std::string normalize_task_text(std::string_view text);

enum class ConditionScope {
	whole,	//全文が条件の欄 (requirements)。見出しの無い箇条書きも条件に数える
	headed,	//説明文 (description)。「完了条件」「前提」と名の付いた所だけを読む
};
TaskConditions read_task_conditions(std::string_view normalized, ConditionScope scope);

} // namespace concordia::ana
