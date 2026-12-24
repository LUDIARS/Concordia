// Domain: service-deployed-notify
// 配備とリリースの知らせの中身 (P7g、計画の決定 43)。I/O を持たない部分。TS 版の次の写し:
//   - src/deploy/service-deployed.ts (配備の知らせの本文・宛先ごとの配送・1 件の扱い。台帳で同じ版は 1 回だけ)
//   - src/deploy/release-published.ts (リリースの知らせの本文と 1 件の扱い。台帳で同じタグは 1 回だけ)
//   - src/deploy/package-updates.ts (Ergo のパッケージ更新のお知らせ。メンションを崩し、(runId, 添字) で 1 回だけ)
//   - src/deploy/project-created.ts (新規プロジェクトの本社の知らせ。控えを 1 回だけ確定させる)
//   - src/deploy/self-deployment.ts の reportSelfDeployment (Cc 自身の配備を起動後に自分で知らせるかの判断)
//   - src/deploy/deployment-targets.ts・notification-target-policy.ts (宛先の決め方。本社は無条件、明示の設定があればその範囲)
//   - src/deploy/service-code-match.ts (Excubitor のサービスコード → project code の登録の行)
//   - src/deploy/service-deployed-runtime.ts の parseTargets・sanitizeSlackMentions
//   - src/api/service-deployed.ts・release-published.ts・package-updates.ts の本文の検査 (zod の形)
// 子会社への送り分け (P9、計画の決定 60) の候補は呼ぶ側が渡す。ソロや組織の登録簿が無いときは空。
// 配備の知らせの「解決したバグ報告」の節は、バグバウンティ (決定 64) が閉じた報告から作って渡す。
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::deploy {

// ---- 宛先 ----

//kind は discord (名前付き webhook) | slack (名前付き webhook) | cc-channel (本社のチャンネルへ Bot で) |
//subsidiary-channel (子会社のチャンネルへ子会社の Bot で。Bot が無ければ本社の Bot)
struct NotifyTarget {
	std::string kind;
	std::string target;
	std::optional<std::string> subsidiary_id{};	//subsidiary-channel のときだけ
	std::optional<std::string> bot_token_enc{};	//同じく。暗号文のまま持ち、応答やログには出さない
	bool operator==(const NotifyTarget&) const = default;
};
//{kind, target, subsidiaryId?} (トークンは載せない)
lapilli::Json target_json(const NotifyTarget& target);

//project_codes.deploy_notify の保存値 → kind が discord / slack / cc-channel で target が文字列の項目だけ (TS 版 parseTargets)
std::vector<NotifyTarget> parse_deploy_notify(const std::string& raw);

//project_codes.deploy_notification / release_notification の明示の設定 (TS 版 ProjectNotificationPolicy)
struct NotificationPolicy {
	bool enabled = false;
	bool hq = false;
	std::string subsidiary_scope = "none";	//none | operating | all | selected
	std::vector<std::string> subsidiary_ids;	//selected のときだけ
};
lapilli::Json policy_json(const NotificationPolicy& policy);
//保存値の読み方。nullopt (未設定) なら今の配り方。読めない値は旧の配り方へ戻さず「無効」(TS 版 parseNotificationPolicy)
std::optional<NotificationPolicy> parse_notification_policy(const std::optional<std::string>& raw);

struct TargetResolution {
	std::vector<NotifyTarget> targets;
	std::size_t hq_count = 0;
	bool subsidiary_eligible = false;
};
lapilli::Json resolution_json(const TargetResolution& resolution);
//子会社の通知先 1 つ (TS 版 SubsidiaryDeploymentCandidate)
struct SubsidiaryCandidate {
	std::string subsidiary_id;
	bool enabled = false;
	std::vector<std::string> projects;	//通知対象のプロジェクト (関係プロジェクトではない)
	std::string kind;	//discord | slack | subsidiary-channel
	std::string target;
	std::optional<std::string> intake_channel_id;
	std::optional<std::string> bot_token_enc;
};
//include_intake なら、受付のチャンネルを持つ子会社にそのチャンネルも足す (明示の設定があるプロジェクトだけ)
using SubsidiaryCandidates = std::function<std::vector<SubsidiaryCandidate>(bool include_intake)>;

//プロジェクト名が一覧に入るか (前後の空白と大小を無視。一覧が空・名前が空なら常に false。TS 版 isProjectNameInScope)
bool is_project_in_scope(const std::string& project, const std::vector<std::string>& projects);

struct TargetInput {
	std::string project;
	std::vector<NotifyTarget> hq;
	std::vector<NotifyTarget> project_targets;
	std::optional<std::string> workflow;	//project_codes.revisor_workflow
	std::vector<SubsidiaryCandidate> subsidiaries;
	std::optional<NotificationPolicy> policy;
};
//TS 版 resolveDeploymentTargets。明示の設定が無ければ本社は無条件、子会社は workflow が revisor で通知対象のプロジェクトのときだけ
TargetResolution resolve_deployment_targets(const TargetInput& input);
//本社の宛先の重複を落とす (TS 版 release-published-runtime.ts の dedupeHq)
std::vector<NotifyTarget> dedupe_targets(const std::vector<NotifyTarget>& targets);

//Excubitor のサービスコード → 登録の行 (code の完全一致 → project 名 → repo_origin の末尾。どちらも大小を無視。
//memoria-server のような部品付きは - より前でも試す)。行の添字を返す
struct ProjectRowLike {
	std::string code;
	std::string project;
	std::optional<std::string> repo_origin;
};
std::optional<std::size_t> match_project_row(const std::vector<ProjectRowLike>& rows, const std::string& service_code);

// ---- 本文 ----

struct ServiceDeployedEvent {
	std::string code;
	std::string previous_hash;
	std::string current_hash;
	std::string version;
	std::string started_at;
	double restart_count = 0;
};

//Revisor の GET /v1/repositories/:id/changes の答えのうち本文に使う分
struct RevisorChanges {
	std::size_t pull_requests = 0;
	std::string notice;
	std::vector<std::string> numbers{};	//PR の番号
};

//TS 版 composeDeploymentNotice (差分が取れなければ「反映のみ」)。resolved は「解決したバグ報告」の節 (無ければ空)
std::string compose_deployment_notice(const ServiceDeployedEvent& event, const std::optional<RevisorChanges>& changes, const std::string& resolved = "");

struct ReleasePublishedEvent {
	std::string repository;
	std::string kind;	//major | minor
	std::string tag;
	std::optional<std::string> previous_tag;
	std::string version;
	std::string title;
	std::string notice;
	std::string release_url;
	std::string published_at;
};
std::string compose_release_notice(const ReleasePublishedEvent& event);

struct PackageUpdateMessage {
	std::string text;
	bool is_private = false;
};
struct PackageUpdateEvent {
	std::string source;	//ergo-watch
	std::string run_id;
	std::vector<PackageUpdateMessage> messages;
};
//@everyone・@here・<@..>・<#..>・<&..>・<!..>・<:name:..> の並びを崩す (TS 版 neutralizePackageUpdateText)
std::string neutralize_package_update_text(std::string_view text);

//Slack の webhook へ出す前に <!channel>・<!here>・<!everyone>・<@ を崩す (TS 版 service-deployed-runtime.ts の sanitizeSlackMentions)
std::string sanitize_slack_mentions(std::string_view text);

struct ProjectCreatedEvent {
	std::string repository;
	std::string code;
	std::string project;
	std::string repo_url;
};
std::string compose_project_created_notice(const ProjectCreatedEvent& event);

// ---- 本文の検査 (TS 版の zod の形。通らなければ nullopt で、口は 400 invalid_body) ----

std::optional<ServiceDeployedEvent> parse_service_deployed(const lapilli::Json& body);
std::optional<ReleasePublishedEvent> parse_release_published(const lapilli::Json& body);
std::optional<PackageUpdateEvent> parse_package_updates(const lapilli::Json& body);
//zod の .datetime() (時差なしの Z、小数秒は任意)
bool is_zod_datetime(std::string_view text);
//zod の .url() (new URL が通るか。lapilli::url::parse で近似する)
bool is_zod_url(std::string_view text);

// ---- 配送 ----

//宛先ごとの送り手。送れなければ throw (文言はそのまま失敗に残す)
struct DeliveryPorts {
	std::function<void(const std::string& name, const std::string& content)> discord;
	std::function<void(const std::string& name, const std::string& content)> slack;
	std::function<void(const std::string& content)> cc_channel;
	std::function<void(const std::string& channel_id, const std::optional<std::string>& bot_token_enc, const std::string& content)> subsidiary_channel;
};

struct DeliveryResult {
	NotifyTarget target;
	std::optional<std::string> error;
};
struct DeliveryOutcome {
	std::vector<DeliveryResult> delivered;
	std::vector<DeliveryResult> failed;
};
lapilli::Json delivery_results_json(const std::vector<DeliveryResult>& results);

//宛先ごとの記録 (C++ 版で足した)。送る前に宛先を控え、届いた宛先だけを消す。届かなかった宛先は、同じ知らせの送り直しで届ける
struct NoticeLedger {
	//今送る宛先の鍵。初めての知らせなら targets の全部、送り直しなら残っている宛先だけ。送る物が無い・同じ知らせを送っている途中なら nullopt
	std::function<std::optional<std::vector<std::string>>(const std::vector<std::string>& targets)> begin;
	std::function<void(const std::string& target)> delivered;
	std::function<void()> end;	//begin が値を返したときに 1 回
};
std::string target_key(const NotifyTarget& target);

//宛先を順に送る。1 つの失敗で残りを止めない (TS 版 deliverDeploymentNotice)
DeliveryOutcome deliver_notice(const std::vector<NotifyTarget>& targets, const std::string& content, const DeliveryPorts& ports);

// ---- 配備の知らせ 1 件 ----

struct DeployProject {
	std::optional<std::string> repo_origin;
	std::vector<NotifyTarget> targets;
	std::string code{};	//登録簿のコード
};

struct DeploymentLookup {
	//登録の行が無ければ nullopt
	std::function<std::optional<DeployProject>(const std::string& code)> find_project;
	//Revisor の差分 (取れなければ nullopt。throw も取れない扱い)
	std::function<std::optional<RevisorChanges>(const std::string& repository, const std::string& from, const std::string& to)> changes;
	//本社の無条件の宛先
	std::function<std::vector<NotifyTarget>()> hq_targets;
	//このデプロイで直ったバグ報告を閉じ、知らせに載せる節を返す。差分が取れたときだけ呼ぶ。失敗しても知らせは止めない
	std::function<std::string(const std::string& project, const ServiceDeployedEvent& event, const std::vector<std::string>& pull_requests)> resolved_reports;
};

struct DeploymentOutcome {
	bool duplicate = false;
	DeliveryOutcome results;
	bool fallback = false;
};
lapilli::Json deployment_outcome_json(const DeploymentOutcome& outcome);

//台帳 (code, 版) に宛先を控えてから配る。もう全部届いていれば duplicate (TS 版 handleServiceDeployment は、届かなかった宛先も duplicate にした)
DeploymentOutcome handle_service_deployment(const ServiceDeployedEvent& event, const NoticeLedger& ledger,
	const DeploymentLookup& lookup, const DeliveryPorts& ports);

// ---- リリースの知らせ 1 件 ----

struct ReleaseOutcome {
	bool duplicate = false;
	bool unconfigured = false;
	DeliveryOutcome results;
};
lapilli::Json release_outcome_json(const ReleaseOutcome& outcome);

//台帳 (repository, tag) に宛先を控えてから配る。宛先が 1 つも無ければ unconfigured (TS 版 handleReleasePublished)
ReleaseOutcome handle_release_published(const ReleasePublishedEvent& event, const NoticeLedger& ledger,
	const std::function<std::vector<NotifyTarget>(const std::string& repository)>& targets, const DeliveryPorts& ports);

//リリースの宛先 (TS 版 createReleaseNoticeLookup の targets)。登録の行が無ければ本社だけ (重複を落として)。
//行があれば release_notification の設定で決める (プロジェクトの deploy_notify は使わない)
struct ReleaseProject {
	std::string project;
	std::optional<std::string> release_notification;
	std::optional<std::string> revisor_workflow;
};
std::vector<NotifyTarget> release_targets(const std::optional<ReleaseProject>& project, const std::vector<NotifyTarget>& hq,
	const SubsidiaryCandidates& subsidiaries = {});

//配備の宛先 (TS 版 createDeploymentLookup の findProject のうち宛先の部分)
std::vector<NotifyTarget> deploy_targets(const std::string& project, const std::string& deploy_notify, const std::optional<std::string>& deploy_notification,
	const std::optional<std::string>& revisor_workflow, const std::vector<NotifyTarget>& hq, const SubsidiaryCandidates& subsidiaries = {});

// ---- パッケージ更新のお知らせ ----

struct PackageUpdateFailure {
	std::size_t index = 0;
	std::string error;
};
struct PackageUpdateOutcome {
	std::size_t delivered = 0;
	std::vector<PackageUpdateFailure> failed;
	bool duplicate = false;
};
lapilli::Json package_outcome_json(const PackageUpdateOutcome& outcome);

struct PackageUpdateLedgerPorts {
	std::function<bool(const std::string& run_id, std::size_t index)> claim;
	std::function<void(const std::string& run_id, std::size_t index)> release;
};
//順に投稿する。投稿済みの添字は飛ばし、失敗した添字は台帳から外して送り直せるようにする (TS 版 handlePackageUpdates)
PackageUpdateOutcome handle_package_updates(const PackageUpdateEvent& event, const PackageUpdateLedgerPorts& ledger,
	const std::function<void(const std::string& content)>& post);

// ---- 新規プロジェクト ----

struct ProjectNoticeOutcome {
	bool skipped = false;
	bool unconfigured = false;
	bool delivered = false;
	std::optional<std::string> failed;
};
lapilli::Json project_notice_outcome_json(const ProjectNoticeOutcome& outcome);

//控えを 1 つだけ確定させてから配る。配れなくても控えは戻さない (TS 版 handleProjectPushed)
ProjectNoticeOutcome handle_project_pushed(const std::function<std::optional<ProjectCreatedEvent>()>& claim, bool channel_configured,
	const std::function<void(const std::string& content)>& post);

// ---- Cc 自身の配備 ----

inline constexpr const char* kSelfServiceCode = "concordia";

//版が変わっていれば配備の事象を返す (どちらかが 7 文字未満・前方一致で同じ版なら nullopt。TS 版 reportSelfDeployment)
std::optional<ServiceDeployedEvent> self_deployment_event(const std::optional<std::string>& current_hash, const std::optional<std::string>& previous_hash,
	const std::string& version, const std::string& started_at);

// ---- 動作確認の結果 (C++ 版で足したもの。決定 42 の残り) ----

//確認の OK・NG が通ったときにデプロイ通知のチャンネルへ出す 1 通。開始 (start) は結果ではないので nullopt。
//確認の文 (message) は Excubitor や git の文を含みうるので、メンションの並びを崩す
std::optional<std::string> compose_confirm_result_notice(const std::string& action, const std::string& service, const std::string& principal,
	const std::string& message);

} // namespace concordia::deploy
