// Domain: governance
// 確認の流れ (P7f)。TS 版の次の写し:
//   - src/release/service-map.ts (リポ名 → Excubitor のサービスコード。catalog の cwd の末尾のディレクトリ名で突き合わせ、60 秒覚える)
//   - src/release/confirm-intake.ts (develop にマージされた PR を確認待ちに積む。同じ merge を何度見ても 1 行。Actio に確認タスクを作る)
//   - src/release/confirm-service.ts (状態機械)
//
//     pending --start--> confirming --ok--> confirmed
//                           |  \--ng--> pending (main 版に戻す)
//                           \--(起動の失敗)--> failed (自動で main 版に戻す)
//
// 起動・停止は必ず Excubitor 経由。main 版と develop 版は同じポートなので同時に動かさない
// (必ず片方を stop してからもう片方を start する)。Cc 自身はサービスを起動しない。
// TS 版の Memoria の確認タスク (Actio に移る前の口) は写していない。Actio が無い構成では TS 版の
// taskStore も Memoria も無い構成と同じく、確認タスクを作らずに台帳だけを進める。
#pragma once
#include "actio/binding.hpp"
#include "checkouts/claims.hpp"
#include "control_cards/repository.hpp"
#include "excubitor/client.hpp"
#include "excubitor/service_work.hpp"
#include "release/clones.hpp"
#include "release/confirm_runs.hpp"

#include <lapilli/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::release {

//develop 版のサービスコード (TS 版 developServiceCode)
std::string develop_service_code(const std::string& code);

// ---- リポ名 → サービスコード ----

inline constexpr std::int64_t kServiceMapTtlMs = 60000;

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: list・now_ms・warn は鍵の中で呼ぶので、そこから呼び返さない
class ServiceMap {
public:
	//list は Excubitor のサービスの一覧 (失敗は throw)
	ServiceMap(std::function<std::vector<excubitor::Service>()> list, std::function<std::int64_t()> now_ms,
		std::function<void(const std::string&)> warn = {});
	//リポ名 (ローカルのクローンのディレクトリ名) のサービスコード。無ければ nullopt (起動を伴わないリポ)
	std::optional<std::string> resolve(const std::string& repo_name);

private:
	std::map<std::string, std::string> load_locked();

	std::function<std::vector<excubitor::Service>()> list_;
	std::function<std::int64_t()> now_ms_;
	std::function<void(const std::string&)> warn_;
	std::mutex mutex_;
	std::optional<std::map<std::string, std::string>> cache_;
	std::int64_t cached_at_ = 0;
};

//catalog の cwd → 突き合わせの鍵 (TS 版 basename(normalize(cwd)).toLowerCase())
std::string service_map_key(const std::string& cwd);

// ---- develop へのマージの受け付け ----

struct DevelopMergeEvent {
	std::string repo_origin;
	std::int64_t pr_number = 0;
	std::string pr_title;
	std::optional<std::string> pr_url;
};

//Actio に作る確認タスク (TS 版 taskStore.create の入力のうち使う分)
struct ConfirmTaskInput {
	std::string repo_name;	//紐付けの選び方 (プロジェクト名として小文字で引く)
	std::string source_ref;	//confirm:<origin>:<n>
	std::string title;	//[確認] <repo> #<n>
	std::string body;
	std::string kind;	//テスト
};

struct IntakeDeps {
	ConfirmRunsRepository* repo = nullptr;
	std::function<std::optional<std::string>(const std::string& repo_name)> resolve_service_code;
	//Actio のタスクを作り、参照 (actio:<id>) を返す。無ければ確認タスクを作らない。失敗は throw
	std::function<std::string(const ConfirmTaskInput&)> create_task;
};

//TS 版 ActioTaskStore.binding(repoName, null): プロジェクト名 (小文字) の範囲で、本社 (subsidiary 無し) の紐付けがちょうど 1 つ。
//無い・複数なら "Actio task project binding missing or ambiguous" を投げる
actio::Binding select_confirm_binding(const std::vector<actio::Binding>& candidates, const std::string& repo_name);

//TS 版 intakeDevelopMerge。新しく積んだときと、まだ確認タスクが無いときだけタスクを作る
ConfirmRunsRepository::Created intake_develop_merge(const IntakeDeps& deps, const DevelopMergeEvent& event);
//TS 版 buildTaskDetails
std::string build_task_details(const std::string& repo_name, const std::optional<std::string>& service_code, const DevelopMergeEvent& event);

// ---- 状態機械 ----

inline constexpr int kLivenessTries = 10;
//Excubitor の死活の確認は 60 秒おき。2 回は通るだけ待つ (10 回で 150 秒)
inline constexpr std::chrono::milliseconds kLivenessInterval{15000};

struct ConfirmServiceDeps {
	ConfirmRunsRepository* repo = nullptr;
	//OK を、始めた人とは別の人に限る。main の配線では組織モードで既定 true、個人モードで既定 false (env CONCORDIA_CONFIRM_SEPARATE_APPROVER が明示されれば優先)
	bool separate_approver = false;
	//Excubitor の起動・停止。できなかったら ok:false、結果が分からなければ throw。どちらも確認の失敗として扱い、main 版を戻す
	std::function<excubitor::ControlResult(const std::string& code, excubitor::ServiceAction action)> control;
	//途中で Concordia が再起動しても続けられる仕事の口。あれば、起動・停止は全部これで頼み、control と is_alive は使わない
	//  使えるかは、頼んだ結果 (死活の確かめまで済んだ成功) だけで決める
	excubitor::ServiceWork* work = nullptr;
	//liveness。since_ms より前の「生きている」は、起動し直す前の記録なので nullopt にする (throw は判定不能として扱う)
	std::function<std::optional<bool>(const std::string& code, std::int64_t since_ms)> is_alive;
	//今動いているか。起動・停止の結果が分からないときに読む。分からなければ nullopt (無い・throw も同じ)
	std::function<std::optional<bool>(const std::string& code)> is_running;
	std::function<std::int64_t()> now_ms;
	GitCommand git;
	NpmCommand npm;
	std::function<std::vector<std::string>()> workspace_roots;
	std::function<void(std::chrono::milliseconds)> sleep;
	//Actio の確認タスクを done にする (repo_name, actio:<id>)。無ければ何もしない (TS 版の taskStore も Memoria も無い構成)
	std::function<void(const std::string& repo_name, const std::string& reference)> complete_task;
	std::function<void(const std::string&)> log;
};

struct ConfirmActionResult {
	bool ok = false;
	std::string message;	//人に返す文 (Discord にそのまま出す)
	std::vector<ConfirmRun> runs;
	//Concordia が止まるので途中で抜けた。台帳は動かしていない。次の起動で resume が続ける
	bool stopped = false;
};

lapilli::Json confirm_action_json(const ConfirmActionResult& result);

class ConfirmService {
public:
	explicit ConfirmService(ConfirmServiceDeps deps);

	//確認の開始: develop クローンを合わせ → ビルド → main 版を止めて develop 版を起動。起動できなければ main 版に戻す
	ConfirmActionResult start(const std::string& service_code, const std::string& approved_by);
	//確認 OK: develop を main に ff で反映 → develop 版を止めて main 版を起動 → 確認タスクを done
	ConfirmActionResult ok(const std::string& service_code, const std::string& approved_by);
	//確認の中止: main 版に戻し、確認は pending へ戻す
	ConfirmActionResult ng(const std::string& service_code, const std::optional<std::string>& reason);
	std::vector<ConfirmRun> list();

	//前の回が残した仕事の続き。何も頼んでいなければ、続けずに閉じる (サービスは動かしていない)
	struct Resumed {
		std::string action;	//start | ok | ng
		std::string service_code;
		std::string principal;
		ConfirmActionResult result;
	};
	//確認の仕事でなければ nullopt
	std::optional<Resumed> resume(const excubitor::Work& work);

private:
	//1 回の起動か停止。投げない
	struct Step {
		bool ok = false;
		bool unknown = false;	//頼みが届いたかも分からないか、相手の都合で始まらなかった。版の側が悪いとは言えない
		std::string error;
		bool stopped = false;	//Concordia が止まる途中。何も決めずに抜ける
	};
	//今の仕事の番号。仕事の口が無ければ空
	using WorkId = std::string;
	//仕事を控えて動かし、止まる途中で抜けたのでなければ閉じる
	ConfirmActionResult in_work(const std::string& kind, const lapilli::Json& input, const std::function<ConfirmActionResult(const WorkId&)>& act);
	static ConfirmActionResult stopping(const std::vector<ConfirmRun>& runs);
	Step operate(const WorkId& work, const excubitor::WorkStep& step);

	//ビルドの後の切り替え。main 版を止めて develop 版を起動する
	ConfirmActionResult switch_to_develop(const WorkId& work, const std::string& service_code, const std::string& develop_sha, bool built,
		const std::vector<ConfirmRun>& runs);
	//main への反映の後の切り替え。develop 版を止めて main 版を起動する
	struct Promoted {
		std::string approved_by;
		std::string main_sha;
		std::string warn;	//人に添える注意
	};
	ConfirmActionResult switch_to_main(const WorkId& work, const std::string& service_code, const Promoted& promoted, const std::vector<ConfirmRun>& runs);
	ConfirmActionResult switch_back(const WorkId& work, const std::string& service_code, const std::optional<std::string>& reason,
		const std::vector<ConfirmRun>& runs);
	std::vector<ConfirmRun> confirming(const std::string& service_code);

	//step は仕事の中の段の名前
	Step stop(const WorkId& work, const std::string& step, const std::string& code);
	//built は、Concordia がこの版をもうビルドしたか
	Step start_up(const WorkId& work, const std::string& step, const std::string& code, bool built = false);
	std::optional<bool> running(const std::string& code);
	//main 版を起動し直す。戻せたら ok
	Step rollback_to_main(const WorkId& work, const std::string& service_code);
	//失敗の文に付ける、main 版の今の状態
	static std::string restored_text(bool restored);
	std::optional<bool> wait_for_liveness(const std::string& code);
	void complete_task(const ConfirmRun& run);
	ConfirmActionResult fail(const std::vector<ConfirmRun>& runs, const std::string& message);
	ConfirmActionResult retryable_failure(const std::vector<ConfirmRun>& runs, const std::string& message);
	//確認中のまま理由を残す (ok・ng をもう一度出せる)
	ConfirmActionResult keep_confirming(const std::vector<ConfirmRun>& runs, const std::string& message);
	void log(const std::string& message) const;

	ConfirmServiceDeps deps_;
};

// ---- 管制カード ----

//「確認待ち」(confirm-pending) と交通整備 (testing-conflict) のカードを台帳に合わせる。台帳が無い出所は触らない。
//交通整備の宣言の表が読めなければその出所は触らない (TS 版の unreadable と同じ)
void sync_release_cards(control_cards::ControlCardRepository& cards, checkouts::ClaimsRepository* claims, ConfirmRunsRepository* confirms,
	const std::function<std::string()>& new_id, std::int64_t now_ms);

} // namespace concordia::release
