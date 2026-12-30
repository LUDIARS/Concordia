// Domain: workflow-loops
// ワークフローのループを見せるための言葉 (spec/feature/workflow-loops.md、計画の決定 89)。
//   Workflow  段の並びと説明。コードに書いた表 (definitions.hpp) だけが作る
//   Item      まわる物の 1 件の今。元の台帳から読むだけで、元の台帳は変えない
//   Counts    通り抜ける物の、段ごとの件数
// Thread-safety: 値だけ。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::loops {

struct Step {
	std::string label;	//画面の短い名前
	std::vector<std::string> codes;	//この段とみなす、元の台帳の状態の名前
	std::string next;	//次へ進む条件
	std::string source;	//画面に出すコードの名前。空なら codes を並べる
};

//段を戻る道 (画面の点線)
struct Detour {
	std::size_t from = 0;
	std::size_t to = 0;
	std::string label;
};

struct Workflow {
	std::string id;
	std::string title;
	bool loops = true;	//false は 1 件ごとに終わる物
	bool ordered = true;	//false は、段を並びの順に通るとは限らない物。画面は、前の段を通ったように塗らない
	std::vector<Step> steps;
	std::string lap_unit;	//「回め」「周め」
	std::string lap_about;	//何の数か
	std::string back;	//戻るときの説明
	std::string source;	//元のデータ
	std::string link;	//今ある画面の道。無ければ空
	std::string link_label;
	std::string item_link;	//1 件ずつの画面があるときの道の頭。後ろに Item::key が付く
	std::string warning;	//C++ 版で欠けている所
	std::optional<Detour> detour;
	//元の台帳が周を数えていない物は、ここの状態から次の状態へ移ったら 1 周とする
	std::vector<std::string> lap_ends;
	std::vector<std::string> lap_begins;
	std::optional<std::size_t> person;	//人の返事を待つ段 (通り抜ける物)

	//code の段。知らない状態なら nullopt
	[[nodiscard]] std::optional<std::size_t> position(std::string_view code) const;
};

//見せる状態。遅れているは、決まった時間のある物だけに使う
enum class Condition { human, late, unknown, moving, resting };
std::string_view name_of(Condition value);

struct PastLap {
	std::int64_t number = 0;
	std::int64_t started_at = 0;
	std::int64_t ended_at = 0;
	bool operator==(const PastLap&) const = default;
};

struct Item {
	std::string key;	//ワークフローの中で 1 つ。人の名前・拠点の名前は入れない
	std::string project;	//プロジェクトのコード。無ければ空
	std::string label;	//見せる名前。管理者と手元の画面だけに出す (記録には残さない)
	std::string code;	//元の台帳の状態の名前
	Condition condition = Condition::moving;
	std::string who;	//だれの番か
	std::string what;	//何を待っているか
	std::optional<std::int64_t> lap;	//元の台帳が数えている周。無ければ記録から数える
	std::optional<std::int64_t> since;	//この段か周に入った時刻。分からなければ記録の時刻を見せる
	std::optional<std::int64_t> changed_at;	//元の台帳が最後に変わった時刻。段に入った時刻とは限らないので、移りを記録するときだけ使う
	std::optional<std::int64_t> due_at;	//これを過ぎると遅れとみなす時刻
	std::vector<PastLap> past;	//元の台帳から分かる前の周。空なら記録から出す
	std::string family;	//周をまたいで鍵が変わる物の、鍵の頭 (スプリント)
	std::string site;	//持ち主を引く拠点 ID。応答には出さない
	bool ended = false;	//もう終わった物。前に記録した物の最後の移りを残すためだけに使い、画面には出さない
};

struct Aside {
	std::string label;	//段の並びから外れた物 (「人へ回した」など)
	std::int64_t count = 0;
	bool operator==(const Aside&) const = default;
};
struct Counts {
	std::vector<std::int64_t> steps;	//Workflow::steps と同じ並び
	std::vector<Aside> asides;	//0 件の物は入れない
	bool operator==(const Counts&) const = default;
};

} // namespace concordia::loops
