// Domain: request-desk
// 依頼窓口の業務判断 (spec/feature/request-desk.md)。I/O を持たない純関数だけを置く。TS 版の次の写し:
//   src/desk/desk-request-policy.ts  受付キー・本文の検査・状態遷移・再送の判定
//   src/desk/routing-policy.ts       対象プロジェクトの決め方・Actio タスクの題
//   src/discord/desk-notices.ts      依頼スレッドの名前と知らせの文面
// C++ 版は依頼をセッションでなく連合のタスク台帳へ積む (計画の推奨 C3、決定 44)。台帳の状態の読み替え
// (decide_ledger_step) と、ランナーへ渡す本文 (desk_ledger_brief)、台帳の状態の知らせの文面は C++ 版で足したもの。
// TS 版のセッションへの最初の指示 (buildDeskStartupPrompt) は写さない (Cc は LLM のセッションを起こさない)。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::desk {

enum class DeskState { accepted, launching, launch_unknown, running, finished, launch_failed };
const char* desk_state_name(DeskState state);
std::optional<DeskState> parse_desk_state(std::string_view text);

inline constexpr std::int64_t kDeskLaunchConfirmWindowMs = 5LL * 60 * 1000;
inline constexpr std::size_t kDeskBodyMaxChars = 7'000;	//受け手へ渡す文の上限 (8000) から、前書きの分を引いた長さ。TS 版は 16000
inline constexpr std::size_t kDeskRequesterMaxChars = 200;
//TS 版 routing-dispatcher.ts の WAIT_MS・POLL_MS と巡回の間隔 (desk-routing の tick)
inline constexpr std::int64_t kDeskWaitMs = 10'000;
inline constexpr std::int64_t kDeskPollMs = 60'000;
inline constexpr std::int64_t kDeskTickMs = 2'000;

//desk_requests の 1 行 (TS 版 DeskRequest。v162 の列を含む)。requester_trusted は C++ 版で足した列
struct DeskRequest {
	std::string id;
	std::string request_key;
	std::string origin;	//web | discord
	std::string requester;
	std::string provider;	//claude | codex
	std::string body;
	DeskState state = DeskState::accepted;
	std::optional<std::string> spawn_id;
	std::optional<std::string> session_id;
	std::optional<std::int64_t> launch_deadline_at;
	std::optional<std::string> error;
	std::optional<std::string> discord_thread_id;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
	std::int64_t revision = 1;
	std::int64_t routing_enabled = 0;
	std::optional<std::string> requested_project;
	std::optional<std::string> project_code;
	std::optional<std::string> routing_repo;
	std::optional<std::string> task_reference;
	std::optional<std::string> previous_session_id;
	std::optional<std::string> delivery;	//waiting | sending | sent | claimed
	std::optional<std::int64_t> delivery_at;
	std::optional<std::string> routing_issue;	//project | launch | delivery
	std::int64_t retry_at = 0;
	//持ち主からの依頼か (管理トークン・持ち主の SSO・持ち主の Discord)。0 なら台帳に untrusted_input で積む
	bool requester_trusted = false;
};

//遷移で書き換える列 (TS 版 DeskRequestPatch)。外側の optional が「書く」、内側の nullopt が NULL
struct DeskRequestPatch {
	std::optional<DeskState> state;
	std::optional<std::optional<std::string>> spawn_id;
	std::optional<std::optional<std::string>> session_id;
	std::optional<std::optional<std::int64_t>> launch_deadline_at;
	std::optional<std::optional<std::string>> error;
	std::optional<std::optional<std::string>> project_code;
	std::optional<std::optional<std::string>> routing_repo;
	std::optional<std::optional<std::string>> task_reference;
	std::optional<std::optional<std::string>> previous_session_id;
	std::optional<std::optional<std::string>> delivery;
	std::optional<std::optional<std::int64_t>> delivery_at;
	std::optional<std::optional<std::string>> routing_issue;
	std::optional<std::int64_t> retry_at;
};
DeskRequest apply_patch(DeskRequest request, const DeskRequestPatch& patch);

//Web の受付キー (web:<client_request_id>)。形が違えば nullopt
std::optional<std::string> web_request_key(std::string_view client_request_id);
//Discord の受付キー (discord:<guild>:<message>)。投稿 1 件 = 依頼 1 件
std::optional<std::string> discord_request_key(std::string_view guild_id, std::string_view message_id);
//受付キーの面 (web | discord)。形が違えば nullopt
std::optional<std::string> origin_of_request_key(std::string_view key);

struct ParsedDeskMessage {
	std::string provider;
	std::string body;
	bool operator==(const ParsedDeskMessage&) const = default;
};
//先頭の [codex] / [claude] (大小を問わない) で CLI を選ぶ。既定は claude
ParsedDeskMessage parse_desk_message(std::string_view text);
//本文の問題 (空・長すぎる)。無ければ nullopt
std::optional<std::string> desk_body_problem(std::string_view body);

bool can_transition(DeskState from, DeskState to);
bool is_terminal(DeskState state);

enum class SubmitDecision { create, existing, conflict };
const char* submit_decision_name(SubmitDecision decision);
//同じ受付キーの再送。同じ中身なら既存、違う中身なら衝突
SubmitDecision decide_submission(const DeskRequest* existing, std::string_view body, std::string_view provider,
	const std::optional<std::string>& project);
//project の保存形 (trim して小文字、空なら nullopt)
std::optional<std::string> normalize_requested_project(const std::optional<std::string>& project);

struct DeskProject {
	std::string code;
	std::string name;
	std::string repo_path;
};
//本文 (先頭の [略号]・語) か上書き (requested_project) で対象を 1 つに決める。決まらなければ nullopt
std::optional<DeskProject> resolve_desk_project(std::string_view body, const std::vector<DeskProject>& projects,
	const std::optional<std::string>& override_code);
//Actio タスクの題 (本文の 1 行目、120 コードポイント)
std::string desk_task_title(std::string_view body);

//---- 知らせ (TS 版 desk-notices.ts) ----
inline constexpr std::string_view kDeskChannelName = "依頼窓口";
std::string desk_thread_name(const DeskRequest& request);
//受付の知らせ。C++ 版の依頼は常に振り分けの対象 (routing_enabled = 1)
std::string accepted_notice(const DeskRequest& request, const std::string& web_url);
//状態の知らせ。出さない状態は nullopt (台帳の状態の文は C++ 版のもの)
std::optional<std::string> state_notice(const DeskRequest& request);
//同じ知らせを 2 度出さないための鍵の後半 (TS 版の [state, routing_issue, session_id, spawn_id])
std::string state_notice_event(const DeskRequest& request);
//"opened" | "closed"
std::string card_notice(std::string_view change, bool human_action, const std::string& summary, const std::optional<std::string>& link);

//---- 台帳 (C++ 版、推奨 C3) ----
//ランナーへ渡す本文。依頼本文は資料として渡す
std::string desk_ledger_brief(const DeskRequest& request, const DeskProject& project);

//台帳で見えた行 (federation::TaskView の要る分)
struct LedgerSnapshot {
	enum class State { queued, leased, done, failed, needs_human, rejected, result_unknown };
	State state = State::queued;
	std::optional<std::string> runner_id;
	std::string summary;	//結果の要約、無ければ精査の理由
};
//台帳に積んだ依頼 (spawn_id が台帳のタスク ID) の次の一歩。snapshot が無いのは台帳に行が無いとき (管制の再起動など)。
//書き換えが無ければ nullopt (呼ぶ側は次の巡回を待つ)
std::optional<DeskRequestPatch> decide_ledger_step(const DeskRequest& request, const std::optional<LedgerSnapshot>& snapshot, std::int64_t now);

//---- Muse 指令キューへの配線 (CONCORDIA_DESK_DELIVERY=muse) ----
//Actio + 連合台帳の代わりに agent_instructions へ agent=muse, type=run_task で積む配線。
//desk 側の遷移は台帳配線と揃える: spawn_id = 指令 ID、delivery sent → claimed (acked)、
//done で finished へ直行 (Actio タスクを閉じる段が無いため)、failed は launch 扱い (retry-launch で積み直す)。
//Muse へ渡す本文。依頼本文は資料として渡す。指令 body の上限 (4000 文字) に収める
std::string desk_muse_brief(const DeskRequest& request, const DeskProject& project);

//指令キューで見えた行 (agent_instructions の status と結果要約)
struct MuseSnapshot {
	enum class State { pending, acked, done, failed };
	State state = State::pending;
	std::string summary;	//結果の要約 (done / failed のとき)
};
//指令を積んだ依頼 (spawn_id が指令 ID) の次の一歩。snapshot が無いのは指令に行が無いとき。
//書き換えが無ければ nullopt (呼ぶ側は次の巡回を待つ)
std::optional<DeskRequestPatch> decide_muse_step(const DeskRequest& request, const std::optional<MuseSnapshot>& snapshot, std::int64_t now);

//CONCORDIA_DESK_PROJECTS (JSON 配列 [{code, project, repo_path}]) の読み取り。
//project_codes 登録簿に書く口が無いため、ローカル起動では env でプロジェクトを seed する回避策。
//形が壊れていれば invalid_argument。code は小文字化して重複を弾く
std::vector<DeskProject> parse_desk_projects_env(std::string_view json);
//登録簿と env seed のマージ (env 優先: 同じ code は env の行で置き換える)
std::vector<DeskProject> merge_desk_projects(const std::vector<DeskProject>& registry, const std::vector<DeskProject>& seed);

//---- JS の文字列の扱い (TS 版と同じ切り方) ----
bool is_js_space(char32_t c);
//String#trim (JS の \s)
std::string js_trim_all(std::string_view text);
//String#slice(0, n) (UTF-16 の単位。サロゲートの組の途中で切れるときは組ごと落とす)
std::string js_slice(std::string_view text, std::size_t units);
//Array.from(text).slice(0, n) (コードポイント)
std::string code_point_slice(std::string_view text, std::size_t count);
std::size_t code_point_count(std::string_view text);
//replace(/\s+/g, " ") (JS の \s の並びを空白 1 つに)
std::string js_collapse_spaces(std::string_view text);

} // namespace concordia::desk
