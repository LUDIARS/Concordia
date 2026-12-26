// Domain: configuration
// 設定の登録簿の項目: LLM・セッション管制・圧縮・委託・ハーネス (TS 版 src/config/settings/definitions/session.ts の写し)。
// 項目を足す・変えるときはここを直し、ほかの矛盾は registry.cpp の validate が起動時に弾く。
#include "settings/definitions/definitions.hpp"

namespace concordia::settings {

using namespace std::string_view_literals;

std::vector<SettingDefinition> llm_settings() {
	return {
		{
			.key = "llm.separate_account_anthropic_api_key"sv, .section = SettingSection::Llm,
			.label = "別アカウントの Anthropic API キー"sv,
			.description = "Concordia 自身のワンショット推論 (claude -p) を動かす組織名義の API キー。Excubitor の Vault から環境変数で注入する。未設定なら推論を起動せず止める (個人ログインへ落とさない)。起動時に読み取って環境変数から外し、子プロセスへ引き継がない。この画面には設定済みかどうかだけを出す。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_ANTHROPIC_API_KEY"sv,
		},
		{
			.key = "llm.separate_account_openai_api_key"sv, .section = SettingSection::Llm,
			.label = "別アカウントの OpenAI API キー"sv,
			.description = "Concordia 自身のワンショット推論 (codex exec) を動かす組織名義の API キー。Excubitor の Vault から環境変数で注入する。未設定なら Codex の推論を起動せず止める (個人ログインへ落とさない)。起動時に読み取って環境変数から外し、この画面には設定済みかどうかだけを出す。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_OPENAI_API_KEY"sv,
		},
		{
			.key = "llm.codex_model_catalog_executable"sv, .section = SettingSection::Llm,
			.label = "モデル一覧取得のCodex実行ファイル"sv,
			.description = "公式モデル一覧を取得するCodex実行ファイルのパス。未指定なら既存CLI解決器で探索する。環境変数から指定する。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CODEX_MODEL_CATALOG_EXECUTABLE"sv,
		},
		{
			.key = "llm.model_roles_file"sv, .section = SettingSection::Llm,
			.label = "モデル役割表の書き出し先"sv,
			.description = "role map (model-roles.json) の書き出し先パス。未指定なら Windows は %LOCALAPPDATA%/LUDIARS、それ以外は $XDG_STATE_HOME/ludiars に置く (Lapilli one-shot と同じ規則)。環境変数から指定する。"sv,
			.kind = SettingKind::String, .env_name = "LUDIARS_MODEL_ROLES_FILE"sv,
		},
		{
			.key = "llm.consult_astra_template"sv, .section = SettingSection::Llm,
			.label = "Astra相談の起動テンプレート"sv,
			.description = "Astra相談で使うcall_name。環境変数から指定し、相談のモデル選択や権限は変えない。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CONSULT_ASTRA_TEMPLATE"sv, .default_value = "astra-mid"sv,
		},
		{
			.key = "llm.consult_opus_template"sv, .section = SettingSection::Llm,
			.label = "Opus相談の起動テンプレート"sv,
			.description = "Opus相談で使うcall_name。環境変数から指定し、相談のモデル選択や権限は変えない。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CONSULT_OPUS_TEMPLATE"sv, .default_value = "opus"sv,
		},
		{
			.key = "llm.disable_claude"sv, .section = SettingSection::Llm,
			.label = "Claude 呼び出しを緊急停止"sv,
			.description = "ON で report / 日報 / summary flags / library 解析の claude CLI 呼び出しを止める。 通常の ON/OFF は runtime 制御側で行う。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DISABLE_CLAUDE"sv, .default_value = false,
		},
		{
			.key = "llm.claude_timeout_ms"sv, .section = SettingSection::Llm,
			.label = "claude CLI タイムアウト (ms)"sv,
			.description = "rule 用 claude CLI サブプロセスを打ち切るまでの時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_CLAUDE_TIMEOUT_MS"sv, .default_value = std::int64_t{120000},
		},
		{
			.key = "llm.chat_renderer"sv, .section = SettingSection::Llm,
			.label = "チャット描画エンジン"sv,
			.description = "中央チャット描画の方式。 空なら cli (サブスク Haiku)。"sv,
			.kind = SettingKind::Enum, .env_name = "CONCORDIA_CHAT_RENDERER"sv, .default_value = "cli"sv, .enum_values = {"cli"sv, "template"sv},
		},
		{
			.key = "llm.chat_model"sv, .section = SettingSection::Llm,
			.label = "チャット描画モデル"sv,
			.description = "中央チャット描画に使うモデル。 空なら haiku。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CHAT_MODEL"sv, .default_value = "haiku"sv,
		},
		{
			.key = "llm.chat_mode"sv, .section = SettingSection::Llm,
			.label = "チャットモード"sv,
			.description = "チャット処理の動作モード指定。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CHAT_MODE"sv,
		},
		{
			.key = "llm.chat_process_role"sv, .section = SettingSection::Llm,
			.label = "チャットプロセス役割"sv,
			.description = "本体 / worker のどちらがチャット処理を担うかの識別子。 worker 起動時に設定される。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CHAT_PROCESS_ROLE"sv,
		},
		{
			.key = "llm.reaction_model_haiku"sv, .section = SettingSection::Llm,
			.label = "リアクション用 Haiku モデル"sv,
			.description = "リアクションワークフローの軽量判定に使うモデル名。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_REACTION_MODEL_HAIKU"sv,
		},
		{
			.key = "llm.reaction_model_sonnet"sv, .section = SettingSection::Llm,
			.label = "リアクション用 Sonnet モデル"sv,
			.description = "リアクションワークフローの本処理に使うモデル名。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_REACTION_MODEL_SONNET"sv,
		},
		{
			.key = "llm.reaction_model_opus"sv, .section = SettingSection::Llm,
			.label = "リアクション用 Opus モデル"sv,
			.description = "リアクションワークフローの上位判断に使うモデル名。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_REACTION_MODEL_OPUS"sv, .default_value = "opus"sv,
		},
		{
			.key = "llm.context_window_tokens"sv, .section = SettingSection::Llm,
			.label = "コンテキスト長の想定 (tokens)"sv,
			.description = "コンテキスト使用率の推定に使う想定ウィンドウ長。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_CONTEXT_WINDOW_TOKENS"sv,
		},
	};
}

std::vector<SettingDefinition> session_settings() {
	return {
		{
			.key = "session.lost_after_sec"sv, .section = SettingSection::Session,
			.label = "lost 判定 (秒)"sv,
			.description = "heartbeat 途絶からこの秒数で lost にする。 短くしすぎると作業中のセッションが lost 化する。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_LOST_AFTER_SEC"sv, .default_value = std::int64_t{1800},
		},
		{
			.key = "session.abandoned_after_sec"sv, .section = SettingSection::Session,
			.label = "abandoned 判定 (秒)"sv,
			.description = "lost からこの秒数で abandoned にする。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_ABANDONED_AFTER_SEC"sv, .default_value = std::int64_t{86400},
		},
		{
			.key = "session.lost_purge_after_sec"sv, .section = SettingSection::Session,
			.label = "lost purge 猶予 (秒)"sv,
			.description = "lost を purge するまでの猶予。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_LOST_PURGE_AFTER_SEC"sv, .default_value = std::int64_t{1800},
		},
		{
			.key = "session.purge_after_days"sv, .section = SettingSection::Session,
			.label = "イベント保持 (日)"sv,
			.description = "session_events を自動 purge するまでの日数。inject の本文を含むので本文の保存期間 (30 日) に揃える。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_PURGE_AFTER_DAYS"sv, .default_value = std::int64_t{30},
		},
		{
			.key = "session.sweeper_interval_ms"sv, .section = SettingSection::Session,
			.label = "sweeper 周期 (ms)"sv,
			.description = "lost / abandoned / purge 判定の走査間隔。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_SWEEPER_INTERVAL_MS"sv, .default_value = std::int64_t{60000},
		},
		{
			.key = "session.reaper_enabled"sv, .section = SettingSection::Session,
			.label = "孤児プロセス回収"sv,
			.description = "終了済みセッションの残プロセスを回収する。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_REAPER_ENABLED"sv, .default_value = true,
		},
		{
			.key = "session.reaper_interval_ms"sv, .section = SettingSection::Session,
			.label = "回収の走査間隔 (ms)"sv,
			.description = "reaper の走査周期。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_REAPER_INTERVAL_MS"sv, .default_value = std::int64_t{300000},
		},
		{
			.key = "session.reaper_min_age_sec"sv, .section = SettingSection::Session,
			.label = "回収の最小 age (秒)"sv,
			.description = "起動からこの秒数未満のプロセスは回収対象にしない (登録レース回避)。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_REAPER_MIN_AGE_SEC"sv, .default_value = std::int64_t{180},
		},
		{
			.key = "session.auto_handover"sv, .section = SettingSection::Session,
			.label = "自動引き継ぎ"sv,
			.description = "Claude セッションの占有トークンが閾値を超えたら、待機時に次セッションへ引き継ぐ。Codex は自前のコンパクションがあるので対象外。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_AUTO_HANDOVER"sv, .default_value = true,
		},
		{
			.key = "session.auto_handover_window_tokens"sv, .section = SettingSection::Session,
			.label = "自動引き継ぎの設定窓 (トークン)"sv,
			.description = "閾値計算の母数。観測の窓ではなくこの値で計算する。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_AUTO_HANDOVER_WINDOW_TOKENS"sv, .default_value = std::int64_t{1000000},
		},
		{
			.key = "session.auto_handover_pct"sv, .section = SettingSection::Session,
			.label = "自動引き継ぎの閾値 (%)"sv,
			.description = "設定窓に対する占有の割合。既定 1M × 70% = 700,000 トークン。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_AUTO_HANDOVER_PCT"sv, .default_value = std::int64_t{70},
		},
		{
			.key = "session.auto_succession_quiet_sec"sv, .section = SettingSection::Session,
			.label = "待機中とみなす静止秒"sv,
			.description = "最後の frame が完了境界で、この秒数新しい frame が無ければ自動の依頼を送ってよい。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_AUTO_SUCCESSION_QUIET_SEC"sv, .default_value = std::int64_t{60},
		},
		{
			.key = "session.repo_agents"sv, .section = SettingSection::Session,
			.label = "リポ担当エージェント"sv,
			.description = "別リポの編集がゲートで止まったとき・リポが分岐したとき、その checkout の担当セッションを立てて渡す。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_REPO_AGENTS"sv, .default_value = true,
		},
		{
			.key = "session.repo_agents_max"sv, .section = SettingSection::Session,
			.label = "リポ担当の上限"sv,
			.description = "1 つの親が同時に持てる担当の数。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_REPO_AGENTS_MAX"sv, .default_value = std::int64_t{3},
		},
		{
			.key = "session.repo_agents_brief_timeout_sec"sv, .section = SettingSection::Session,
			.label = "依頼文の待ち時間 (秒)"sv,
			.description = "担当の準備後、親の repo-brief をこの秒数待つ。過ぎたら取り下げる。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_REPO_AGENTS_BRIEF_TIMEOUT_SEC"sv, .default_value = std::int64_t{600},
		},
		{
			.key = "session.reaper_lost_grace_sec"sv, .section = SettingSection::Session,
			.label = "回収の復帰猶予 (秒)"sv,
			.description = "lost 化から Lictor tree を回収するまでの復帰待ち。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_REAPER_LOST_GRACE_SEC"sv, .default_value = std::int64_t{300},
		},
		{
			.key = "session.reaper_session_end_grace_sec"sv, .section = SettingSection::Session,
			.label = "session-end 回収猶予 (秒)"sv,
			.description = "session-end 完了通知を待ってから、ended session の残プロセスを保険回収するまでの猶予。保存後の次回走査から反映する。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_REAPER_SESSION_END_GRACE_SEC"sv, .db_key = "admin.reaper_session_end_grace_sec"sv,
			.default_value = std::int64_t{300}, .editable = true, .min_value = 1,
		},
		{
			.key = "session.thinking_messages_enabled"sv, .section = SettingSection::Session,
			.label = "thinking をチャットへ流す"sv,
			.description = "assistant の thinking を session_messages に記録して WebUI / Discord へ出すか。 OFF (既定) では thinking frame を落とす。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_THINKING_MESSAGES_ENABLED"sv, .db_key = "admin.thinking_messages_enabled"sv,
			.default_value = false, .editable = true,
		},
		{
			.key = "session.enforce_session_secret"sv, .section = SettingSection::Session,
			.label = "セッション秘密と本人印の検証を強制する"sv,
			.description = "ON にすると launch_origin の記録なしセッションを本人扱いせず、委託・クラウド投入・タスク作成で x-concordia-session-secret の一致を求める。 OFF (既定) の間も session_secret の発行と x-concordia-owner-stamp の記録は行い、既存セッションは従来どおり動く (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md 段 6)。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_ENFORCE_SESSION_SECRET"sv, .db_key = "admin.enforce_session_secret"sv, .default_value = false,
			.editable = true,
		},
		{
			.key = "session.language_guard_enabled"sv, .section = SettingSection::Session,
			.label = "英語化したら日本語へ戻す"sv,
			.description = "セッションの発言が英語だけになったら「日本語で」と 1 回 inject する。 日本語に戻るか人間の発言が届くまで再送しない (spec/feature/session-language-guard.md)。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.language_guard_enabled"sv, .default_value = true, .editable = true,
		},
		//既定 OFF: 無人の入力は個人契約のセッションへ渡さない (spec/feature/personal-contract-auto-stop.md)。
		//DB に ON が残っていても、別アカウントの経路ができるまでは動かない。実効値を OFF と表示する。
		{
			.key = "session.goal_stop_question_guard_enabled"sv, .section = SettingSection::Session,
			.label = "ゴールを止める質問に答える"sv,
			.description = "依頼済みのゴールへ自力で進める前提整備・手段選択を選ばせるだけの質問のうち、Genius の判断カードで判断できるものだけ、カードに基づいて Cc が回答する (回答者は Genius と記録し、Discord / Slack のカードも回答済みにする)。Genius 不在・前例なし・人の好みや破壊的操作の質問は人間に残す (spec/feature/goal-stop-question-guard.md)。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.goal_stop_question_guard_enabled"sv, .default_value = false, .editable = true,
			.stopped_note = "個人契約では無人の回答を渡さないため、別アカウントで動かす経路ができるまで OFF (spec/feature/personal-contract-auto-stop.md)"sv,
		},
		{
			.key = "session.control_session_enabled"sv, .section = SettingSection::Session,
			.label = "管制セッションを動かす"sv,
			.description = "Cc の全セッションを見守る管制セッションを 1 つだけ常駐させ、進捗ボード (上書き)・Discord の「管制」チャンネル (状況確認と一括指示)・自動確認でも変化の無いセッションへの追加指示を動かす。OFF (既定) では起動せず、ON 中の管制セッションへは終了を促す (spec/feature/control-session.md)。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.control_session_enabled"sv, .default_value = false, .editable = true,
		},
		{
			.key = "session.control_session_reaper_enabled"sv, .section = SettingSection::Session,
			.label = "管制が子セッションを片付ける"sv,
			.description = "他セッションの作業指示で Cc が起動した子セッション (リポ担当・委託 run の子・親を持つ spawn) が役目を終えたか反応しないとき、管制が終了を案内し、10 分後も同じなら既存の終了経路で閉じる。待ち・未保存の変更・照会できない事実があれば閉じない。管制セッションが OFF なら動かない。OFF で即止まる (spec/feature/control-session.md §9)。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.control_session_reaper_enabled"sv, .default_value = true, .editable = true,
		},
		{
			.key = "session.control_session_body_enabled"sv, .section = SettingSection::Session,
			.label = "Cc 内の管制セッション本体を起動する"sv,
			.description = "Cc v5 では管制の判断を dots (管制カードの捌きと催促) と巡回に分け、Cc 内の常駐 Claude 管制セッションは起動しない (既定 OFF)。ON にすると v4 までと同じく管制セッションを 1 つ常駐させ、停止の要約を送る。OFF の間も進捗ボード・巡回の追加指示・片付け・毎時まとめ・管制チャンネルは「管制セッションを動かす」に従って動く (spec/feature/control-session.md §1)。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.control_session_body_enabled"sv, .default_value = false, .editable = true,
		},
		//DB に ON が残っていても、別アカウントの経路ができるまでは起動しない。実効値を OFF と表示する。
		{
			.key = "desk.enabled"sv, .section = SettingSection::Session,
			.label = "依頼窓口で新しい依頼を受け付ける"sv,
			.description = "Web の /desk と Discord の「依頼窓口」チャンネルで依頼を受け付け、作業セッションを起動する (既定 OFF)。OFF で新規受付だけを止める。受付済みの依頼と起動したセッションは影響を受けない (spec/feature/request-desk.md)。依頼窓口からの起動は他人起点なので、別アカウントで起動する経路ができるまでは ON にしても起動しない (spec/feature/personal-contract-auto-stop.md)。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.desk_enabled"sv, .default_value = false, .editable = true,
			.stopped_note = "依頼窓口からの起動は他人起点なので、別アカウントで起動する経路ができるまで OFF (spec/feature/personal-contract-auto-stop.md)"sv,
		},
		{
			.key = "desk.department_id"sv, .section = SettingSection::Session,
			.label = "依頼窓口から起動するセッションの部署"sv,
			.description = "依頼から起動する作業セッションの部署 ID (「AI総合 / 雑用」)。空なら部署なしで起動する。存在しない部署 ID は使わない (spec/feature/request-desk.md)。"sv,
			.kind = SettingKind::String, .db_key = "admin.desk_department_id"sv, .editable = true,
		},
		{
			.key = "control_cards.dots_triage_enabled"sv, .section = SettingSection::Session,
			.label = "管制カードの捌きを dots に頼む"sv,
			.description = "開いている管制カードの集合が変わったら (最短 10 分あけて) 指令ブリッジで dots に card_triage 指令を出し、回答の優先度・担当者・催促時刻・催促文・まとめ先を適用する (既定 ON)。OFF でも既定の捌き (優先度 normal、催促は 24 時間後) で回る (spec/feature/control-cards.md)。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.control_cards_dots_triage_enabled"sv, .default_value = true, .editable = true,
		},
		{
			.key = "launch_proposals.expire_days"sv, .section = SettingSection::Session,
			.label = "起動の提案の有効期限 (日)"sv,
			.description = "pending のまま放置された起動の提案 (launch_proposals) を expired にするまでの日数 (既定 7 日、1〜90 日)。"sv,
			.kind = SettingKind::Integer, .db_key = "admin.launch_proposals_expire_days"sv, .default_value = std::int64_t{7}, .editable = true, .min_value = 1,
		},
		{
			.key = "launch_proposals.morning_digest_hour"sv, .section = SettingSection::Session,
			.label = "朝のまとめの配信時刻 (時)"sv,
			.description = "確認待ち (pending) の起動の提案を 1 通にまとめて管制チャンネルへ出す時刻 (0〜23 時、既定 8 時)。0 件や深夜帯 (23:00–05:00) は出さない。"sv,
			.kind = SettingKind::Integer, .db_key = "admin.launch_proposals_morning_digest_hour"sv, .default_value = std::int64_t{8}, .editable = true,
			.min_value = 0, .max_value = 23,
		},
		{
			.key = "control_session.dots_report_enabled"sv, .section = SettingSection::Session,
			.label = "動いているセッションを dots に定期報告する"sv,
			.description = "管制が ON の間、動いているセッションの観測 (DUET.md の項目: state・revision・プロバイダ・紐付くタスクなど) を指令ブリッジの notify_only 指令で dots へ定期的に届ける (既定 ON)。受け取られていない前回の報告は新しい報告を積む前に閉じる (spec/feature/control-session.md §14)。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.control_session_dots_report_enabled"sv, .default_value = true, .editable = true,
		},
		{
			.key = "control_session.dots_report_interval_minutes"sv, .section = SettingSection::Session,
			.label = "dots への定期報告の間隔 (分)"sv,
			.description = "動いているセッションを dots へ報告する間隔。10〜1440 分、範囲外は既定の 60 分。"sv,
			.kind = SettingKind::Integer, .db_key = "admin.control_session_dots_report_interval_minutes"sv, .default_value = std::int64_t{60}, .editable = true,
			.min_value = 10,
		},
		{
			.key = "session.stall_nudge_enabled"sv, .section = SettingSection::Session,
			.label = "停止セッションの続行 nudge"sv,
			.description = "停止したセッションに続行を促す。既定 OFF: 停滞時の注入は無人の入力で、個人契約のセッションには渡さない (spec/feature/personal-contract-auto-stop.md)。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_STALL_NUDGE_ENABLED"sv, .default_value = false,
		},
		{
			.key = "session.stall_nudge_interval_ms"sv, .section = SettingSection::Session,
			.label = "停止 nudge の走査間隔 (ms)"sv,
			.description = "停止判定の走査周期。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_STALL_NUDGE_INTERVAL_MS"sv, .default_value = std::int64_t{600000},
		},
		{
			.key = "session.stall_idle_sec"sv, .section = SettingSection::Session,
			.label = "停止とみなす無更新 (秒)"sv,
			.description = "transcript がこの秒数更新されなければ停止とみなす。 既定は巡回間隔と同じ 10 分 (2026-08-09 指示)。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_STALL_IDLE_SEC"sv, .default_value = std::int64_t{600},
		},
		{
			.key = "session.stall_nudge_cooldown_sec"sv, .section = SettingSection::Session,
			.label = "停止 nudge の cooldown (秒)"sv,
			.description = "一度 nudge したら次まで空ける秒数。 既定は停止判定と同じ。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_STALL_NUDGE_COOLDOWN_SEC"sv, .default_value = std::int64_t{600},
		},
		{
			.key = "session.idle_nudge_sec"sv, .section = SettingSection::Session,
			.label = "完了後の催促 (秒)"sv,
			.description = "final_answer から依頼元へ通知するまでの秒数。 0 以下で無効。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_IDLE_NUDGE_SEC"sv, .default_value = std::int64_t{120},
		},
		{
			.key = "session.inquiry_cache_sec"sv, .section = SettingSection::Session,
			.label = "お伺いの再送抑止 (秒)"sv,
			.description = "同一 session / category のお伺いを抑える秒数。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_INQUIRY_CACHE_SEC"sv, .default_value = std::int64_t{60},
		},
		{
			.key = "session.inquiry_score_min"sv, .section = SettingSection::Session,
			.label = "判断カード採用の最低 score"sv,
			.description = "Genius 判断カードを採用する最低スコア (0..1)。 範囲外は既定に戻す。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_INQUIRY_SCORE_MIN"sv, .default_value = "0.6"sv,
		},
		{
			.key = "session.default_supervisor"sv, .section = SettingSection::Session,
			.label = "既定の上長"sv,
			.description = "`discord:<uid>` 形式。 空なら上長メンションを行わない。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_DEFAULT_SUPERVISOR"sv,
		},
		{
			.key = "session.satelles_launcher"sv, .section = SettingSection::Session,
			.label = "Satelles 起動コマンド"sv,
			.description = "codex-sdk headless runner の起動コマンド (`;` 区切り)。 既定は PATH 上の satelles。"sv,
			.kind = SettingKind::StringList, .env_name = "CONCORDIA_SATELLES_LAUNCHER"sv, .default_value = std::vector<std::string_view>{"satelles"sv},
		},
		{
			.key = "session.mac_spawn"sv, .section = SettingSection::Session,
			.label = "macOS 対話 spawn 方式"sv,
			.description = "macOS の対話 spawn を Terminal.app で起動するか、Lictor detached で直接起動するか。"sv,
			.kind = SettingKind::Enum, .env_name = "CONCORDIA_MAC_SPAWN"sv, .default_value = "terminal"sv, .enum_values = {"terminal"sv, "direct"sv},
		},
		{
			.key = "session.satelles_codex_runtime"sv, .section = SettingSection::Session,
			.label = "Satelles codex 実行環境"sv,
			.description = "codex-sdk (Satelles) が内部の codex をどこで動かすか。 native (既定) は Windows 上で直接、 wsl は WSL 内の Linux codex を起動する (Windows 版 codex の CreateProcessWithLogonW 経由 lsass ログオンセッションリーク — upstream #33356 / #35940 — の回避策)。"sv,
			.kind = SettingKind::Enum, .env_name = "CONCORDIA_SATELLES_CODEX_RUNTIME"sv, .default_value = "native"sv, .enum_values = {"native"sv, "wsl"sv},
		},
		{
			.key = "session.satelles_codex_sandbox"sv, .section = SettingSection::Session,
			.label = "Satelles Codex sandbox"sv,
			.description = "Cc が起動する Codex セッションの sandbox 制約。 codex-sdk (Satelles) にはそのまま、 ターミナルの codex (Lictor) には danger-full-access のときだけ LICTOR_CODEX_SANDBOX として渡す。 danger-full-access は委託と forum テンプレート起動にだけ許可する。"sv,
			.kind = SettingKind::Enum, .env_name = "SATELLES_CODEX_SANDBOX"sv, .enum_values = {"read-only"sv, "workspace-write"sv, "danger-full-access"sv},
		},
		{
			.key = "session.satelles_wsl_distro"sv, .section = SettingSection::Session,
			.label = "Satelles WSL ディストリビューション"sv,
			.description = "runtime=wsl のときに codex を起動する WSL ディストリ名。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_SATELLES_WSL_DISTRO"sv, .default_value = "Ubuntu"sv,
		},
		{
			.key = "session.satelles_wsl_user"sv, .section = SettingSection::Session,
			.label = "Satelles WSL ユーザー"sv,
			.description = "runtime=wsl のときに codex を起動する WSL 内ユーザー名。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_SATELLES_WSL_USER"sv, .default_value = "ubuntu"sv,
		},
		{
			.key = "session.satelles_wsl_codex_binary"sv, .section = SettingSection::Session,
			.label = "Satelles WSL codex バイナリ"sv,
			.description = "runtime=wsl のときに WSL 内で起動する codex 実行ファイル名 / パス。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_SATELLES_WSL_CODEX_BINARY"sv, .default_value = "codex"sv,
		},
	};
}

std::vector<SettingDefinition> compaction_settings() {
	return {
		{
			.key = "compaction.auto_pct"sv, .section = SettingSection::Compaction,
			.label = "使用率の表示基準 (%)"sv,
			.description = "コンテキスト残量レポートに表示する参考基準。自動コンパクションは発火しない。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_COMPACTION_AUTO_PCT"sv,
		},
		{
			.key = "compaction.clear_wait_ms"sv, .section = SettingSection::Compaction,
			.label = "clear 後の待ち (ms)"sv,
			.description = "コンテキスト clear 後に次の入力を送るまでの待ち。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_COMPACTION_CLEAR_WAIT_MS"sv,
		},
		{
			.key = "compaction.timeout_ms"sv, .section = SettingSection::Compaction,
			.label = "タイムアウト (ms)"sv,
			.description = "コンパクション全体を打ち切るまでの時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_COMPACTION_TIMEOUT_MS"sv,
		},
		{
			.key = "compaction.elicit_timeout_ms"sv, .section = SettingSection::Compaction,
			.label = "引き出しタイムアウト (ms)"sv,
			.description = "引き継ぎ内容の生成を打ち切るまでの時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_COMPACTION_ELICIT_TIMEOUT_MS"sv,
		},
		{
			.key = "compaction.elicit_quiet_ms"sv, .section = SettingSection::Compaction,
			.label = "引き出しの静穏待ち (ms)"sv,
			.description = "出力が止まってから完了とみなすまでの待ち。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_COMPACTION_ELICIT_QUIET_MS"sv,
		},
		{
			.key = "compaction.elicit_poll_ms"sv, .section = SettingSection::Compaction,
			.label = "引き出しのポーリング間隔 (ms)"sv,
			.description = "引き継ぎ生成の進捗確認間隔。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_COMPACTION_ELICIT_POLL_MS"sv,
		},
		{
			.key = "compaction.model"sv, .section = SettingSection::Compaction,
			.label = "コンパクション用モデル"sv,
			.description = "引き継ぎ生成に使うモデル名。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_COMPACTION_MODEL"sv,
		},
	};
}

std::vector<SettingDefinition> delegation_settings() {
	return {
		{
			.key = "delegation.parent_question_escalation_sec"sv, .section = SettingSection::Delegation,
			.label = "委託質問を人間へ上げるまでの猶予 (秒)"sv,
			.description = "委託子の質問はまず委託元 (親) だけに配信する。 親がこの秒数だけ裁かなければ人間へ上げる。 0 以下で自動エスカレーション無効。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_PARENT_QUESTION_ESCALATION_SEC"sv, .default_value = std::int64_t{300},
		},
		{
			.key = "delegation.domain_preamble"sv, .section = SettingSection::Delegation,
			.label = "ドメイン前置きを付与"sv,
			.description = "委託プロンプトへ対象リポジトリのドメイン情報を前置きする。明示的な 0 で無効化する。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DELEGATION_DOMAIN_PREAMBLE"sv, .default_value = true,
		},
		{
			.key = "delegation.invoice_skill_command"sv, .section = SettingSection::Delegation,
			.label = "請求書スキルのコマンド名"sv,
			.description = "月末請求書テンプレが呼ぶスキルのコマンド名 (先頭の / は不要)。 空なら請求書ファイル作成の手順をテンプレに載せない — 存在しないコマンドを 指す行を渡すより、無いほうが不足が読み取れる。"sv,
			.kind = SettingKind::String, .db_key = "delegation.invoice_skill_command"sv, .default_value = ""sv, .editable = true,
			.pattern = StringPattern{R"re(^[A-Za-z][A-Za-z0-9_-]{0,63}$)re"sv, "expected a slash-command name without the leading slash"sv, is_command_name},
		},
		{
			.key = "delegation.partner_display_name"sv, .section = SettingSection::Delegation,
			.label = "取引先の表示名"sv,
			.description = "記事レビュー等のパートタイマー本文で使う取引先名。 空なら「取引先」という一般名詞へ落とす。"sv,
			.kind = SettingKind::String, .db_key = "delegation.partner_display_name"sv, .default_value = ""sv, .editable = true,
			.pattern = StringPattern{R"re(^[^\p{Cc}\p{Cf}]{1,100}$)re"sv, "expected a single-line display name of at most 100 characters"sv, is_display_name},
		},
		{
			.key = "delegation.max_concurrency"sv, .section = SettingSection::Delegation,
			.label = "委託の同時実行上限"sv,
			.description = "同時に走らせる委託 run の上限。"sv,
			.kind = SettingKind::Integer, .db_key = "admin.delegation_max_concurrency"sv, .default_value = std::int64_t{4}, .editable = true, .min_value = 0,
		},
		{
			.key = "delegation.auto_loop_max_concurrency"sv, .section = SettingSection::Delegation,
			.label = "オートループの同時処理上限"sv,
			.description = "オートループが同時に予約できる委託数。"sv,
			.kind = SettingKind::Integer, .db_key = "auto_loop.max_concurrency"sv, .default_value = std::int64_t{3}, .editable = true, .min_value = 1,
		},
		{
			.key = "delegation.auto_loop_regression_max_days"sv, .section = SettingSection::Delegation,
			.label = "期限付き回帰テストの保持日数"sv,
			.description = "回帰テスト作成 PR のマージから削除判定までの業務日数。適用範囲は新しくマージされた回帰テスト。"sv,
			.kind = SettingKind::Integer, .db_key = "auto_loop.regression_max_days"sv, .default_value = std::int64_t{7}, .editable = true, .min_value = 1,
			.max_value = 365,
		},
		{
			.key = "delegation.auto_loop_regression_max_runs"sv, .section = SettingSection::Delegation,
			.label = "期限付き回帰テストの実行回数"sv,
			.description = "回帰テストを削除判定するまでの実行回数。適用範囲は新しくマージされた回帰テスト。"sv,
			.kind = SettingKind::Integer, .db_key = "auto_loop.regression_max_runs"sv, .default_value = std::int64_t{7}, .editable = true, .min_value = 1,
			.max_value = 365,
		},
		{
			.key = "delegation.watchdog_enabled"sv, .section = SettingSection::Delegation,
			.label = "委託 watchdog"sv,
			.description = "委託先が黙り込んだときに状況報告を促す。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.delegation_watchdog_enabled"sv, .default_value = true, .editable = true,
		},
		{
			.key = "delegation.watchdog_idle_sec"sv, .section = SettingSection::Delegation,
			.label = "watchdog の無応答判定 (秒)"sv,
			.description = "この秒数報告が無ければ nudge する。"sv,
			.kind = SettingKind::Integer, .db_key = "admin.delegation_watchdog_idle_sec"sv, .default_value = std::int64_t{1800}, .editable = true,
			.min_value = 1,
		},
		{
			.key = "delegation.watchdog_max_nudges"sv, .section = SettingSection::Delegation,
			.label = "watchdog の最大 nudge 回数"sv,
			.description = "同じ run に対して促す上限回数。"sv,
			.kind = SettingKind::Integer, .db_key = "admin.delegation_watchdog_max_nudges"sv, .default_value = std::int64_t{3}, .editable = true,
			.min_value = 1,
		},
		{
			.key = "delegation.watchdog_unstarted_sec"sv, .section = SettingSection::Delegation,
			.label = "委託プロンプト未達の判定 (秒)"sv,
			.description = "spawn からこの秒数、 委託先の transcript が 1 行も無ければプロンプト未達とみなして送り直す。"sv,
			.kind = SettingKind::Integer, .db_key = "admin.delegation_watchdog_unstarted_sec"sv, .default_value = std::int64_t{300}, .editable = true,
			.min_value = 1,
		},
		{
			.key = "delegation.finished_run_scan_enabled"sv, .section = SettingSection::Delegation,
			.label = "終了済み run のプロセス残留を走査する"sv,
			.description = "run が completed / failed になってもプロセスが残る事象 (2026-09-05) を検出する。 検出のみで停止はしない。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.delegation_finished_run_scan_enabled"sv, .default_value = true, .editable = true,
		},
		{
			.key = "delegation.finished_run_auto_reap"sv, .section = SettingSection::Delegation,
			.label = "残ったプロセスを自動停止する"sv,
			.description = "検出した残留プロセスを taskkill で停止する。 共有インフラの lifecycle 操作なので既定 OFF。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.delegation_finished_run_auto_reap"sv, .default_value = false, .editable = true,
		},
		{
			.key = "delegation.finished_run_grace_sec"sv, .section = SettingSection::Delegation,
			.label = "残留とみなすまでの猶予 (秒)"sv,
			.description = "run が終了扱いになってからこの秒数は残留と判定しない。 session-end flush と Discord 投稿の時間を見込む。"sv,
			.kind = SettingKind::Integer, .db_key = "admin.delegation_finished_run_grace_sec"sv, .default_value = std::int64_t{600}, .editable = true,
			.min_value = 1,
		},
		{
			.key = "delegation.watchdog_interval_ms"sv, .section = SettingSection::Delegation,
			.label = "watchdog の走査間隔 (ms)"sv,
			.description = "watchdog の走査周期。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_DELEGATION_WATCHDOG_INTERVAL_MS"sv,
		},
		{
			.key = "delegation.partial_requeue_max_depth"sv, .section = SettingSection::Delegation,
			.label = "partial 再委託の最大深度"sv,
			.description = "partial の残作業を新しい run へ再委託できる連鎖の上限。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_PARTIAL_REQUEUE_MAX_DEPTH"sv, .default_value = std::int64_t{2}, .min_value = 0,
			.max_value = 32,
		},
		{
			.key = "delegation.fast_mode"sv, .section = SettingSection::Delegation,
			.label = "fast mode"sv,
			.description = "委託先セッションを fast mode で起動する。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DELEGATION_FAST_MODE"sv, .default_value = false,
		},
		{
			.key = "delegation.goal_and_go"sv, .section = SettingSection::Delegation,
			.label = "goal-and-go"sv,
			.description = "委託先の自走継続を既定で有効にする (2026-08-24 決定: 基本有効)。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DELEGATION_GOAL_AND_GO"sv, .default_value = true,
		},
		{
			.key = "delegation.goal_and_go_idle_sec"sv, .section = SettingSection::Delegation,
			.label = "自走の再開待ち (秒)"sv,
			.description = "完了後この秒数で自走を再開する。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_GOAL_AND_GO_IDLE_SEC"sv, .default_value = std::int64_t{300},
		},
		{
			.key = "delegation.goal_and_go_max_continuations"sv, .section = SettingSection::Delegation,
			.label = "自走の最大継続回数"sv,
			.description = "人間のターンが挟まるまでの自走上限。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_GOAL_AND_GO_MAX_CONTINUATIONS"sv, .default_value = std::int64_t{6},
		},
		{
			.key = "delegation.goal_and_go_max_runtime_sec"sv, .section = SettingSection::Delegation,
			.label = "自走の最大実行時間 (秒)"sv,
			.description = "人間の関与なしに走り続けられる上限。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_GOAL_AND_GO_MAX_RUNTIME_SEC"sv, .default_value = std::int64_t{7200},
		},
		{
			.key = "delegation.teardown_retry_sec"sv, .section = SettingSection::Delegation,
			.label = "終了指示の再送間隔 (秒)"sv,
			.description = "決定論終了 ladder の session-end 再送間隔。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_TEARDOWN_RETRY_SEC"sv, .default_value = std::int64_t{300},
		},
		{
			.key = "delegation.teardown_force_sec"sv, .section = SettingSection::Delegation,
			.label = "強制終了までの時間 (秒)"sv,
			.description = "終了指示を無視した active セッションを強制終了するまでの時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_TEARDOWN_FORCE_SEC"sv, .default_value = std::int64_t{900},
		},
		{
			.key = "delegation.ask_detach_sec"sv, .section = SettingSection::Delegation,
			.label = "未回答質問の切り離し時間 (秒)"sv,
			.description = "質問カードを残して run を blocked 化するまでの時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_ASK_DETACH_SEC"sv, .default_value = std::int64_t{1800},
		},
		{
			.key = "delegation.subsidiary_guard_timeout_ms"sv, .section = SettingSection::Delegation,
			.label = "子会社ガードのタイムアウト (ms)"sv,
			.description = "子会社 delegation のガード判定を打ち切るまでの時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_SUBSIDIARY_GUARD_TIMEOUT_MS"sv,
		},
	};
}

std::vector<SettingDefinition> harness_settings() {
	return {
		{
			.key = "harness.main_push_allowlist"sv, .section = SettingSection::Harness,
			.label = "main 直 push 許可リスト"sv,
			.description = "main への直接 push を許可するリポジトリ名または絶対パスの一覧。 空配列は例外なしを明示する。"sv,
			.kind = SettingKind::StringList, .env_name = "HARNESS_MAIN_PUSH_ALLOWLIST"sv, .db_key = "harness.main_push_allowlist"sv,
			.default_value = std::vector<std::string_view>{}, .editable = true, .list_env_format = ListEnvFormat::CommaOrNewline,
		},
		{
			.key = "harness.strong_impl_models"sv, .section = SettingSection::Harness,
			.label = "強推論の実装モデル"sv,
			.description = "実装ゲートで 「強い」 と扱うモデル名の一覧。"sv,
			.kind = SettingKind::StringList, .db_key = "harness.strong_impl_models"sv, .default_value = std::vector<std::string_view>{"fable"sv, "sol-ultra"sv},
			.editable = true,
		},
		{
			.key = "harness.intent_model"sv, .section = SettingSection::Harness,
			.label = "意図解析モデル"sv,
			.description = "プロンプト意図の判定に使うモデル名。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_HARNESS_INTENT_MODEL"sv,
		},
		{
			.key = "harness.root_command_relax"sv, .section = SettingSection::Harness,
			.label = "作業ルート直下コマンドの緩和"sv,
			.description = "作業ルート直下でのコマンド実行を許す緩和 (TB-ROOT-CMD)。既定で有効で、0 を指定すると従来の deny に戻す (復旧手段)。環境変数から指定する。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_HARNESS_ROOT_COMMAND_RELAX"sv,
		},
		{
			.key = "harness.prompt_analyzer"sv, .section = SettingSection::Harness,
			.label = "プロンプト解析"sv,
			.description = "ローカル LLM によるプロンプト解析を有効にする。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_PROMPT_ANALYZER"sv, .default_value = false,
		},
		{
			.key = "harness.prompt_analyzer_base_url"sv, .section = SettingSection::Harness,
			.label = "解析 LLM の base URL"sv,
			.description = "OpenAI 互換エンドポイント。 既定はローカル Ollama。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_PROMPT_ANALYZER_BASE_URL"sv, .default_value = "http://127.0.0.1:11434/v1"sv,
		},
		{
			.key = "harness.prompt_analyzer_model"sv, .section = SettingSection::Harness,
			.label = "解析 LLM のモデル"sv,
			.description = "プロンプト解析に使うモデル名。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_PROMPT_ANALYZER_MODEL"sv,
		},
		{
			.key = "harness.prompt_analyzer_api_key"sv, .section = SettingSection::Harness,
			.label = "解析 LLM の API キー"sv,
			.description = "ローカル LLM では通常不要。 API には実値を返さない。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_PROMPT_ANALYZER_API_KEY"sv,
		},
		{
			.key = "harness.prompt_analyzer_timeout_ms"sv, .section = SettingSection::Harness,
			.label = "解析タイムアウト (ms)"sv,
			.description = "プロンプト解析を打ち切るまでの時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_PROMPT_ANALYZER_TIMEOUT_MS"sv,
		},
		{
			.key = "harness.prompt_analyzer_max_tokens"sv, .section = SettingSection::Harness,
			.label = "解析の最大トークン"sv,
			.description = "解析応答の上限トークン。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_PROMPT_ANALYZER_MAX_TOKENS"sv,
		},
		{
			.key = "harness.prompt_research"sv, .section = SettingSection::Harness,
			.label = "事前調査"sv,
			.description = "Anatomia / Thaleia を引いてプロンプトに事前調査を添える。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_PROMPT_RESEARCH"sv, .default_value = false,
		},
		{
			.key = "harness.prompt_research_anatomia_url"sv, .section = SettingSection::Harness,
			.label = "事前調査の Anatomia URL"sv,
			.description = "事前調査だけ別の Anatomia を向けるときの上書き。 未設定なら共通設定に従う。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_PROMPT_RESEARCH_ANATOMIA_URL"sv,
		},
		{
			.key = "harness.prompt_research_thaleia_url"sv, .section = SettingSection::Harness,
			.label = "事前調査の Thaleia URL"sv,
			.description = "事前調査だけ別の Thaleia を向けるときの上書き。 未設定なら共通設定に従う。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_PROMPT_RESEARCH_THALEIA_URL"sv,
		},
	};
}

} // namespace concordia::settings
