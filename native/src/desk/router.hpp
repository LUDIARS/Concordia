// Domain: request-desk
// 依頼の振り分け (TS 版 src/desk/routing-dispatcher.ts の写しのうち、対象プロジェクトの決定と Actio タスクの登録・終了の照合)。
// TS 版はこの後プロジェクト管制のセッションを起こして依頼を届けるが、Cc は LLM のセッションを起こさないので写さない。
// C++ 版は Actio に登録した依頼を連合のタスク台帳に積み (計画の推奨 C3、決定 44)、台帳の状態を依頼へ写す:
//   - 台帳へ積む: state launching、spawn_id = 台帳のタスク ID、delivery sent
//     持ち主からの依頼でなければ untrusted_input で積む (専用の組織ランナーだけが受け取れる)。持ち主の依頼は個人の
//     ランナーも受け取れる (個人の契約 subscription、決定 24)
//   - ランナーが受け取った: running、delivery claimed
//   - ランナーが済ませた: routing_issue delivery (人が結果を確かめ Actio タスクを閉じる。閉じれば finished)
//   - 失敗・人の判断・断り・台帳に無い: routing_issue launch (人が retry-launch で積み直す)
//   - Actio タスクが done / cancelled: finished
// 1 回の tick で 1 件だけ進める (TS 版と同じ)。台帳が無い構成 (solo・連合の待ち受けなし) では Actio への登録までで止まる。
// CONCORDIA_DESK_DELIVERY=muse のときは配信先を agent_instructions へ差し替える (DeskDelivery::muse)。
// Actio への登録はせず、spawn_id = 指令 ID、acked で claimed、done で finished へ直行、failed は launch 扱い。
// trusted でない依頼は Muse へ流さず routing_issue=delivery で止める (受け手の絞り込みが無いため)。
#pragma once
#include "desk/repository.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::desk {

inline constexpr std::string_view kNoLedgerError =
	"タスク台帳がありません (連合の待ち受け CONCORDIA_FEDERATION_LISTEN=1 の org で積みます)。Actio タスクから手で進めてください。";
inline constexpr std::string_view kUnreachableError = "Actio または配信先を確認できません。表示中の依頼を再照合します。";

//台帳に積む 1 件 (federation::SubmitTaskInput の要る分)
struct LedgerSubmission {
	std::string project;
	std::string provider;
	bool untrusted_input = false;
	std::string brief;
};

//配信先。ledger は既存 (Actio + 連合台帳)、muse は agent_instructions への指令登録
//(CONCORDIA_DESK_DELIVERY=muse)。muse では Actio への登録をしない
enum class DeskDelivery { ledger, muse };

struct DeskRouterPorts {
	std::function<std::int64_t()> now;
	std::function<std::vector<DeskProject>()> projects;
	//Actio にタスクを作り参照 (actio:<id>) を返す。sourceRef は desk:<依頼 ID>。失敗は例外
	std::function<std::string(const DeskRequest&, const DeskProject&)> create_task;
	//Actio のタスクの状態 (pending・delegated・done・cancelled)。失敗は例外
	std::function<std::string(const DeskProject&, const std::string& reference)> task_status;
	//台帳。空なら台帳なし
	std::function<std::string(const LedgerSubmission&)> ledger_submit;
	std::function<std::optional<LedgerSnapshot>(const std::string& task_id)> ledger_get;
	//配信先 (既定は台帳)。muse のときは create_task / task_status / ledger_* を使わない
	DeskDelivery delivery = DeskDelivery::ledger;
	//Muse へ指令を登録し指令 ID を返す。同じ依頼の再登録は同じ指令を返す冪等な口にすること
	//(dedupe_key = desk:<依頼 ID>。retry-launch の後の再投入だけは新しい指令でよい)。失敗は例外
	std::function<std::string(const DeskRequest&, const DeskProject&)> muse_submit;
	//指令の状態。行が無ければ nullopt。失敗は例外
	std::function<std::optional<MuseSnapshot>(const std::string& instruction_id)> muse_get;
	//状態・参照・確認・配達の変わった依頼 (知らせとカードの同期)
	std::function<void(const DeskRequest&)> on_change;
	std::function<void(const std::string&)> log;
};

class DeskRouter {
public:
	DeskRouter(DeskRepository& repo, DeskRouterPorts ports);
	//予定を過ぎた 1 件を進める。進めた依頼があれば true
	bool tick();

private:
	void route(const DeskRequest& request);
	std::optional<DeskRequest> update(const DeskRequest& request, const DeskRequestPatch& patch);
	DeskRepository& repo_;
	DeskRouterPorts ports_;
};

} // namespace concordia::desk
