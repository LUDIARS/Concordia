// Domain: configuration
// @spec Concordia 設定キー正本 (config-reference)
// 設定の登録簿の項目: ワークフロー・PR キュー・GitHub Issue・連合・マネジメント・運転スイッチ (TS 版 src/config/settings/definitions/operations.ts の写し)。
// 項目を足す・変えるときはここを直し、ほかの矛盾は registry.cpp の validate が起動時に弾く。
#include "settings/definitions/definitions.hpp"

namespace concordia::settings {

using namespace std::string_view_literals;

std::vector<SettingDefinition> workflow_settings() {
	return {
		{
			.key = "workflow.reaction_enabled"sv, .section = SettingSection::Workflow,
			.label = "リアクションワークフロー"sv,
			.description = "絵文字リアクションで処理を起動する仕組みを有効にする。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_REACTION_WORKFLOW"sv, .db_key = "admin.reaction_workflow_enabled"sv, .default_value = false,
			.editable = true,
		},
		{
			.key = "workflow.cc_enabled"sv, .section = SettingSection::Workflow,
			.label = "Cc ワークフロー"sv,
			.description = "Cc 側のワークフロー処理を有効にする。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_CC_WORKFLOW"sv, .db_key = "admin.cc_workflow_enabled"sv, .default_value = false,
			.editable = true,
		},
		{
			.key = "workflow.revisor_auto_submit_enabled"sv, .section = SettingSection::Workflow,
			.label = "Revisor 自動提出"sv,
			.description = "セッション終了時に作業ブランチを Revisor の local PR として自動提出する。 既定 ON (レビュー発火が黙って消えないようにするため)。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.revisor_auto_submit_enabled"sv, .default_value = true, .editable = true,
		},
		{
			.key = "workflow.reaction_action_policies"sv, .section = SettingSection::Workflow,
			.label = "アクション別ポリシー (子会社可否/要求権限)"sv,
			.description = "リアクションアクションごとの子会社での可否と要求権限の上書き。 編集は専用 UI で行う。"sv,
			.kind = SettingKind::Json, .db_key = "admin.reaction_action_policies"sv, .default_value = EmptyMap{}, .managed_by = "設定 > リアクションワークフロー"sv,
		},
		{
			.key = "workflow.reaction_emoji_overrides"sv, .section = SettingSection::Workflow,
			.label = "絵文字 → アクション対応"sv,
			.description = "リアクション絵文字と起動アクションの対応表。 対応の追加・削除は専用 UI で行う。"sv,
			.kind = SettingKind::Json, .db_key = "admin.reaction_emoji_overrides"sv, .default_value = EmptyMap{}, .managed_by = "設定 > リアクションワークフロー"sv,
		},
		{
			.key = "daily_goal.checkpoint_minutes"sv, .section = SettingSection::Workflow,
			.label = "デイリーゴールの確認間隔 (分)"sv,
			.description = "専用セッションの進み具合を確認する間隔。 確認は Goal & Go の予算を戻す唯一の契機になる。"sv,
			.kind = SettingKind::Integer, .db_key = "admin.daily_goal_checkpoint_minutes"sv, .default_value = std::int64_t{60}, .editable = true,
			.min_value = 5, .max_value = 1440,
		},
		{
			.key = "daily_goal.day_boundary"sv, .section = SettingSection::Workflow,
			.label = "デイリーゴールの業務日の境界 (締切)"sv,
			.description = "業務日の区切り。 この時刻から翌日のこの時刻までを 1 日とし、 翌日のこの時刻を締切として走っているゴールを止め、 日のまとめを Memoria の日記とノートへ記載する。"sv,
			.kind = SettingKind::String, .db_key = "admin.daily_goal_day_boundary"sv, .default_value = "04:00"sv, .editable = true,
			.pattern = StringPattern{R"re(^([01]?\d|2[0-3]):[0-5]\d$)re"sv, "HH:MM (24 時間表記)"sv, is_clock_time},
		},
		{
			.key = "daily_goal.reminder_time"sv, .section = SettingSection::Workflow,
			.label = "デイリーゴールの通知時刻"sv,
			.description = "この時刻までにその日のゴール・下書き・「目標なし」が 1 件も無ければ、 デイリーゴールチャンネルへ 1 回だけ通知する。"sv,
			.kind = SettingKind::String, .db_key = "admin.daily_goal_reminder_time"sv, .default_value = "09:00"sv, .editable = true,
			.pattern = StringPattern{R"re(^([01]?\d|2[0-3]):[0-5]\d$)re"sv, "HH:MM (24 時間表記)"sv, is_clock_time},
		},
		{
			.key = "workflow.rwf_plugin_path"sv, .section = SettingSection::Workflow,
			.label = "RWF 旧プラグインパス（廃止）"sv,
			.description = "互換表示のみ。外部コードは読み込まれません。ローカルスキルとリアクションWFの定義データを使用してください。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_RWF_PLUGIN_PATH"sv,
		},
		{
			.key = "workflow.mode"sv, .section = SettingSection::Workflow,
			.label = "ワークフローモード"sv,
			.description = "workflow worker プロセスの動作モード識別子。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_WORKFLOW_MODE"sv,
		},
		{
			.key = "workflow.director_impl_call_name"sv, .section = SettingSection::Workflow,
			.label = "Director 実装委託テンプレ"sv,
			.description = "Director 巡回が実装工程の委託に使う call name。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_DIRECTOR_IMPL_CALL_NAME"sv, .default_value = "sonnet-mid"sv,
		},
		{
			.key = "workflow.director_ask_call_name"sv, .section = SettingSection::Workflow,
			.label = "Director 問診委託テンプレ"sv,
			.description = "Director 巡回が人間への問いを組み立てさせる読み取り専用セッションの call name。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_DIRECTOR_ASK_CALL_NAME"sv, .default_value = "sonnet-ask"sv,
		},
		{
			.key = "workflow.curiosity_call_name"sv, .section = SettingSection::Workflow,
			.label = "散歩セッション委託テンプレ"sv,
			.description = "散歩セッションが読み取り専用の投稿に使う call name。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CURIOSITY_CALL_NAME"sv, .default_value = "sonnet-walk"sv,
		},
		//タスクワークフロー v3.0 で Actio がタスク本文・状態の正本になったため、 repo ごとの
		//投入先を env で持つ (actio-binding.ts が読む JSON 配列)。 中身は project / owner /
		//token 名といった環境固有の識別子なので、 `secret` にして API へ実値を出さない
		//("設定されているか" だけが分かればよい)。 kind: "json" は map 前提で配列を空に潰す。
		{
			.key = "workflow.actio_task_bindings"sv, .section = SettingSection::Workflow,
			.label = "Actio タスク投入先バインディング"sv,
			.description = "リポジトリごとの Actio 投入先 (repoPath / project / projectId / ownerId / tokenEnv / subsidiaryId / teamId) の JSON 配列。 本社のローカル個人運用は Actio 登録から自動解決するため省略可能。 明示設定の変更には再起動が要る。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_ACTIO_TASK_BINDINGS"sv,
		},
		{
			.key = "workflow.conflux_url"sv, .section = SettingSection::Workflow,
			.label = "Conflux の接続先"sv,
			.description = "合流・ビルド通知を送る Conflux の base URL。 https、 または loopback の http だけ受ける (それ以外は起動時に拒否)。 Conflux のトークンと両方あるときだけ通知する。 変更には再起動が要る。"sv,
			.kind = SettingKind::String, .env_name = "CONFLUX_URL"sv,
		},
		{
			.key = "workflow.conflux_hook_token"sv, .section = SettingSection::Workflow,
			.label = "Conflux の hook トークン"sv,
			.description = "Conflux の hook を呼ぶときのトークン。 Conflux の接続先と両方あるときだけ通知する。 API には実値を返さない。 変更には再起動が要る。"sv,
			.kind = SettingKind::Secret, .env_name = "CONFLUX_HOOK_TOKEN"sv,
		},
	};
}

std::vector<SettingDefinition> pr_queue_settings() {
	return {
		{
			.key = "pr_queue.reconcile_enabled"sv, .section = SettingSection::PrQueue,
			.label = "PR 突合を有効化"sv,
			.description = "登録済み PR の状態を GitHub と突き合わせる。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_PR_RECONCILE_ENABLED"sv, .default_value = false,
		},
		{
			.key = "pr_queue.reconcile_min"sv, .section = SettingSection::PrQueue,
			.label = "PR 突合の間隔 (分)"sv,
			.description = "突合の実行間隔。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_PR_RECONCILE_MIN"sv,
		},
		{
			.key = "pr_queue.full_sync_enabled"sv, .section = SettingSection::PrQueue,
			.label = "PR 全件同期を有効化"sv,
			.description = "Organization の PR を全件取得して同期する。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_PR_FULL_SYNC_ENABLED"sv, .default_value = false,
		},
		{
			.key = "pr_queue.full_sync_min"sv, .section = SettingSection::PrQueue,
			.label = "全件同期の間隔 (分)"sv,
			.description = "全件同期の実行間隔。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_PR_FULL_SYNC_MIN"sv,
		},
		{
			.key = "pr_queue.full_sync_limit"sv, .section = SettingSection::PrQueue,
			.label = "全件同期の取得上限"sv,
			.description = "1 回の同期で取得する PR 数の上限。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_PR_FULL_SYNC_LIMIT"sv,
		},
		{
			.key = "pr_queue.sync_owner"sv, .section = SettingSection::PrQueue,
			.label = "同期対象の owner"sv,
			.description = "同期対象の GitHub owner。 未設定ならワークスペースの Organization に従う。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_PR_SYNC_OWNER"sv,
		},
		{
			.key = "pr_queue.revisor_workflow_token"sv, .section = SettingSection::PrQueue,
			.label = "Revisor ワークフロートークン"sv,
			.description = "local PR の提出・マージ・再審査に使う Revisor のトークン。 正本は DB (revisor_config) で、 secret-box 暗号化して保存する。 env からは読まない。 API には実値を返さない。"sv,
			.kind = SettingKind::Secret, .db_key = "workflow_token_enc"sv, .db_store = SettingStore::Revisor, .managed_by = "設定 > Revisor"sv,
		},
		{
			.key = "deploy_notify.webhook_discord"sv, .section = SettingSection::DeployNotify,
			.label = "デプロイ通知 Discord webhook"sv,
			.description = "project registry の deploy_notify で kind=discord, target=discord を指定したときに使う Discord incoming webhook URL。 正本は DB (discord_config) で secret-box 暗号化。"sv,
			.kind = SettingKind::Secret, .db_key = "deploy_webhook_url_enc"sv, .db_store = SettingStore::Discord, .editable = true,
		},
		{
			.key = "deploy_notify.webhook_slack"sv, .section = SettingSection::DeployNotify,
			.label = "デプロイ通知 Slack webhook"sv,
			.description = "project registry の deploy_notify で kind=slack, target=slack を指定したときに使う Slack incoming webhook URL。 正本は DB (slack_config) で secret-box 暗号化。"sv,
			.kind = SettingKind::Secret, .db_key = "deploy_webhook_url_enc"sv, .db_store = SettingStore::Slack, .editable = true,
		},
		{
			.key = "playtest_notify.webhook_slack"sv, .section = SettingSection::PlaytestNotify,
			.label = "AI プレイテスト通知 Slack webhook"sv,
			.description = "Ingenium の AI プレイテスト感想を投稿する Slack incoming webhook URL。 正本は DB (slack_config) で secret-box 暗号化。 未設定なら Slack へは投稿しない。"sv,
			.kind = SettingKind::Secret, .db_key = "playtest_webhook_url_enc"sv, .db_store = SettingStore::Slack, .editable = true,
		},
		{
			.key = "playtest_notify.intake_token"sv, .section = SettingSection::PlaytestNotify,
			.label = "AI プレイテスト受け口の鍵"sv,
			.description = "POST /v1/events/playtest-review の x-excubitor-token に求める受け口専用の鍵 (32 文字以上の乱数)。 設定するとこの鍵と一致しない要求は 本文を読まずに 401。 未設定ならデプロイ通知と共有の鍵 (無ければ loopback 運用だけ通す) の従来どおり。 schema_meta に secret-box で暗号化して保存され、 API には実値を返さない。 漏れたらここで差し替えると古い鍵は即無効になる。"sv,
			.kind = SettingKind::Secret, .db_key = "playtest_notify.intake_token"sv, .db_store = SettingStore::Meta, .editable = true,
			.pattern = StringPattern{R"re(^\S{32,}$)re"sv, "空白を含まない 32 文字以上"sv, is_long_token},
		},
		{
			.key = "playtest_notify.slack_channel_id"sv, .section = SettingSection::PlaytestNotify,
			.label = "AI プレイテスト動画の Slack チャンネル"sv,
			.description = "run の動画が付いた AI プレイテスト感想を、 Slack Bot (「Slack」の Bot トークン) で動画ごと投稿する Slack チャンネル ID。 incoming webhook はファイルを運べないため、 動画を Slack に載せるときだけ使う。 未設定なら動画付きの run も Slack へは投稿文だけを webhook で送る。"sv,
			.kind = SettingKind::String, .db_key = "playtest_notify.slack_channel_id"sv, .db_store = SettingStore::Meta, .editable = true,
		},
		{
			.key = "playtest_notify.tabula_enabled"sv, .section = SettingSection::PlaytestNotify,
			.label = "AI プレイテスト感想を Tabula にも投稿する"sv,
			.description = "ON にすると、 Discord / Slack と同じ投稿文を Tabula に共有ページとして載せる (同じ run は 1 ページ)。 接続先と取り込みトークンは「兄弟サービス」の Tabula の設定 (技術相談と共用) を使う。 未設定なら失敗として返す。"sv,
			.kind = SettingKind::Boolean, .db_key = "playtest_notify.tabula_enabled"sv, .db_store = SettingStore::Meta, .default_value = false,
			.editable = true,
		},
		{
			.key = "playtest_notify.muse_relay_enabled"sv, .section = SettingSection::PlaytestNotify,
			.label = "Muse の試遊結果を中継する"sv,
			.description = "ON (既定) なら、 Muse が playtest 指令の result の detail.review に入れた感想を Voluptas へ保存し (「兄弟サービス」の Voluptas の設定)、 記録 ID を付けて上と同じ宛先へ告知する。 OFF にすると新しい結果の中継と再試行を止める (指令の受付は変わらない)。"sv,
			.kind = SettingKind::Boolean, .db_key = "playtest_notify.muse_relay_enabled"sv, .db_store = SettingStore::Meta, .default_value = true,
			.editable = true,
		},
	};
}

std::vector<SettingDefinition> github_issue_settings() {
	return {
		{
			.key = "github.issue_label"sv, .section = SettingSection::Github,
			.label = "起動ラベル"sv,
			.description = "この名前のラベルが Issue に付いたら修正ワークフローを起動する。 既定 `Cc`。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_GITHUB_ISSUE_LABEL"sv, .db_key = "github.issue_label"sv, .default_value = "Cc"sv,
			.editable = true,
		},
		{
			.key = "github.trusted_actors"sv, .section = SettingSection::Github,
			.label = "信頼実行者 (GitHub login)"sv,
			.description = "追加の確認なしで修正を走らせてよい GitHub アカウント。 ここに載らない相手の Issue は 握り潰さず、 人間の承認待ちとして止める (承認インボックスと設定画面にボタンが出る)。 **空 = 全件が承認待ち**。 Issue は誰でも立てられるので、 ここを開けた分だけ無確認で動く。"sv,
			.kind = SettingKind::StringList, .env_name = "CONCORDIA_GITHUB_TRUSTED_ACTORS"sv, .db_key = "github.trusted_actors"sv,
			.default_value = std::vector<std::string_view>{}, .editable = true, .list_env_format = ListEnvFormat::CommaOrNewline,
		},
		{
			.key = "github.poll_interval_min"sv, .section = SettingSection::Github,
			.label = "取りこぼしポーリング間隔 (分)"sv,
			.description = "webhook が届かなかった Issue を拾い直す間隔。 webhook が主、 これは保険。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_GITHUB_POLL_MIN"sv, .db_key = "github.poll_interval_min"sv, .default_value = std::int64_t{5},
			.editable = true, .min_value = 1, .max_value = 1440,
		},
		{
			.key = "github.base_branch"sv, .section = SettingSection::Github,
			.label = "GitHub PR の base"sv,
			.description = "作成する Pull Request の取り込み先ブランチ。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_GITHUB_BASE_BRANCH"sv, .db_key = "github.base_branch"sv, .default_value = "main"sv,
			.editable = true,
		},
		{
			.key = "github.fix_call_name"sv, .section = SettingSection::Github,
			.label = "起動する委託テンプレ"sv,
			.description = "Issue の修正を委ねる delegation template の call name。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_GITHUB_FIX_CALL_NAME"sv, .db_key = "github.fix_call_name"sv,
			.default_value = "github-issue-fix"sv, .editable = true,
		},
		{
			.key = "github.webhook_secret"sv, .section = SettingSection::Github,
			.label = "webhook secret"sv,
			.description = "GitHub webhook の署名 (X-Hub-Signature-256) を検証する秘密。 正本は DB (github_config) で secret-box 暗号化して保存する。 **リポジトリごとに持つのが正**で、 このキーはリポジトリ別が 無いときのフォールバック (移行用)。 どちらも未設定の間 webhook は 503 で全拒否する。"sv,
			.kind = SettingKind::Secret, .db_key = "webhook_secret_enc"sv, .db_store = SettingStore::Github, .managed_by = "設定 > GitHub Issue ワークフロー"sv,
		},
	};
}

std::vector<SettingDefinition> federation_settings() {
	return {
		{
			.key = "federation.listen_enabled"sv, .section = SettingSection::Federation,
			.label = "本社 listener を立てる"sv,
			.description = "拠点からの接続を受ける連合 listener を起動する。 既定 OFF (opt-in)。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_FEDERATION_LISTEN"sv, .default_value = false,
		},
		{
			.key = "federation.inquiry_accept"sv, .section = SettingSection::Federation,
			.label = "拠点間ワンショット調査を受ける"sv,
			.description = "1 のとき他拠点からの調査依頼で、 この PC の作業ルート配下に読み取り専用の claude -p を動かす。 既定 OFF。 別アカウント (API キー) で動かせるまでは 1 にしても調査を断り、 受付ログだけ残す (spec/feature/federation-link.md SPEC-FED-INQUIRY)。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_FEDERATION_INQUIRY_ACCEPT"sv, .default_value = false,
		},
		{
			.key = "federation.site_mirror"sv, .section = SettingSection::Federation,
			.label = "拠点のセッションを本社へ映す"sv,
			.description = "拠点で動かす設定。 1 のときだけ、 拠点で起動したセッションの会話を本社の Session フォーラムへ映す。 既定 OFF (拠点の持ち主が有効にしたときだけ)。 映す本文は秘密情報を伏せてから送る (spec/feature/federation-link.md SPEC-FED-SITE-SESSION-MIRROR)。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_FEDERATION_SITE_MIRROR"sv, .default_value = false,
		},
		{
			.key = "federation.allow_any_remote"sv, .section = SettingSection::Federation,
			.label = "listener の接続元を制限しない"sv,
			.description = "1 のとき loopback・tailnet 以外からの接続も受ける。 TLS 前段 (逆プロキシ) で守る構成だけで使う。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE"sv, .default_value = false,
		},
		{
			.key = "federation.listen_host"sv, .section = SettingSection::Federation,
			.label = "listener の bind ホスト"sv,
			.description = "連合 listener の待ち受けアドレス。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_FEDERATION_LISTEN_HOST"sv,
		},
		{
			.key = "federation.listen_port"sv, .section = SettingSection::Federation,
			.label = "listener のポート"sv,
			.description = "連合 listener のポート。 listener 有効時は必須 (暗黙の既定ポートで外部面を立てない)。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_FEDERATION_LISTEN_PORT"sv,
		},
		{
			.key = "federation.hq_url"sv, .section = SettingSection::Federation,
			.label = "本社 URL (拠点ロール)"sv,
			.description = "拠点が接続する本社の wss:// URL。 未設定なら拠点クライアントは起動しない。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_FEDERATION_HQ_URL"sv,
		},
		{
			.key = "federation.site_id"sv, .section = SettingSection::Federation,
			.label = "拠点 ID"sv,
			.description = "この拠点の識別子。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_FEDERATION_SITE_ID"sv,
		},
		{
			.key = "federation.site_token"sv, .section = SettingSection::Federation,
			.label = "拠点トークン"sv,
			.description = "拠点が本社へ接続するときの認証トークン。 API には実値を返さない。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_FEDERATION_SITE_TOKEN"sv,
		},
		{
			.key = "federation.outbox_max_rows"sv, .section = SettingSection::Federation,
			.label = "outbox の上限行数"sv,
			.description = "拠点別 outbox の上限。 超過は最古から破棄。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_FEDERATION_OUTBOX_MAX"sv, .default_value = std::int64_t{10000},
		},
		{
			.key = "federation.outbox_ttl_sec"sv, .section = SettingSection::Federation,
			.label = "outbox の TTL (秒)"sv,
			.description = "outbox エントリの保持期間。 超過は破棄。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_FEDERATION_OUTBOX_TTL_SEC"sv, .default_value = std::int64_t{604800},
		},
	};
}

std::vector<SettingDefinition> management_settings() {
	return {
		{
			.key = "management.listen_enabled"sv, .section = SettingSection::Management,
			.label = "dots 専用の入口を立てる"sv,
			.description = "リモート PC の dots から 6 操作だけを受ける listener を起動する。 既定 OFF。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_MANAGEMENT_LISTEN"sv, .default_value = false,
		},
		{
			.key = "management.listen_host"sv, .section = SettingSection::Management,
			.label = "入口の bind ホスト"sv,
			.description = "入口の待ち受けアドレス。 未設定は 127.0.0.1。 Tailscale のアドレスを指定して使う。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_MANAGEMENT_LISTEN_HOST"sv,
		},
		{
			.key = "management.listen_port"sv, .section = SettingSection::Management,
			.label = "入口のポート"sv,
			.description = "入口のポート。 有効時は必須 (暗黙の既定ポートで外部面を立てない)。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_MANAGEMENT_LISTEN_PORT"sv,
		},
		{
			.key = "management.public_host"sv, .section = SettingSection::Management,
			.label = "入口の公開ホスト名"sv,
			.description = "Cloudflare Tunnel で公開するホスト名。 この Host 宛ての要求は Access の JWT を必須にする。 設定時は team / aud も必須。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_MANAGEMENT_PUBLIC_HOST"sv,
		},
		{
			.key = "management.cf_access_team_domain"sv, .section = SettingSection::Management,
			.label = "Access の team domain"sv,
			.description = "https://<team>.cloudflareaccess.com。 未設定なら Excubitor runtime-config の cloudflareAccess.teamDomain を使う。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_MANAGEMENT_CF_ACCESS_TEAM_DOMAIN"sv,
		},
		{
			.key = "management.cf_access_aud"sv, .section = SettingSection::Management,
			.label = "Access の audience tag"sv,
			.description = "入口用 Access アプリの AUD。 未設定なら Excubitor runtime-config の cloudflareAccess.audience を使う。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_MANAGEMENT_CF_ACCESS_AUD"sv,
		},
	};
}

std::vector<SettingDefinition> runtime_settings() {
	return {
		{
			.key = "scheduler.kaizen_cloud_max_per_run"sv, .section = SettingSection::Runtime,
			.label = "日次カイゼンの Cloud 投入上限"sv,
			.description = "dots の日次カイゼン回答 1 件から Codex Cloud に自動投入する提案の上限です。"sv,
			.kind = SettingKind::Integer, .db_key = "scheduler.kaizen_cloud_max_per_run"sv, .default_value = std::int64_t{3}, .editable = true, .min_value = 1,
			.max_value = 10,
		},
		{
			.key = "runtime.codex_model_catalog_executable"sv, .section = SettingSection::Runtime,
			.label = "codex のモデル一覧を取る実行ファイル"sv,
			.description = "日次のモデル一覧の更新で codex のモデル一覧を読むときに使う実行ファイルのパス。 未設定なら自動で探す。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CODEX_MODEL_CATALOG_EXECUTABLE"sv,
		},
		{
			.key = "runtime.chat_muted"sv, .section = SettingSection::Runtime,
			.label = "チャット投稿をミュート"sv,
			.description = "ON の間、 Cc からのチャット投稿を止める。 既定 ON。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.chat_muted"sv, .default_value = true, .editable = true,
		},
		{
			.key = "runtime.rules_enabled"sv, .section = SettingSection::Runtime,
			.label = "rule engine を有効化"sv,
			.description = "rule engine による自動処理を有効にする。 既定 OFF。"sv,
			.kind = SettingKind::Boolean, .db_key = "admin.rules_enabled"sv, .default_value = false, .editable = true,
		},
		{
			.key = "runtime.lictor_mode"sv, .section = SettingSection::Runtime,
			.label = "Lictor 実行モード"sv,
			.description = "auto / dev / prod。 dev はチェックアウトの dist、 prod は配布 exe を使う。"sv,
			.kind = SettingKind::Enum, .db_key = "admin.lictor_mode"sv, .default_value = "auto"sv, .editable = true,
			.enum_values = {"auto"sv, "dev"sv, "prod"sv},
		},
		{
			.key = "runtime.lictor_dev_path"sv, .section = SettingSection::Runtime,
			.label = "Lictor dev パス"sv,
			.description = "dev モードで使う Lictor チェックアウトの場所。"sv,
			.kind = SettingKind::String, .db_key = "admin.lictor_dev_path"sv, .editable = true,
		},
		{
			.key = "runtime.lictor_prod_exe"sv, .section = SettingSection::Runtime,
			.label = "Lictor prod 実行ファイル"sv,
			.description = "prod モードで使う Lictor 実行ファイル。"sv,
			.kind = SettingKind::String, .db_key = "admin.lictor_prod_exe"sv, .editable = true,
		},
		{
			.key = "runtime.daily_token_budget"sv, .section = SettingSection::Runtime,
			.label = "1 日のトークン予算"sv,
			.description = "0 で無制限。 超過時の扱いはコスト機能側の判断に従う。"sv,
			.kind = SettingKind::Integer, .db_key = "admin.daily_token_budget"sv, .default_value = std::int64_t{0}, .editable = true, .min_value = 0,
		},
		{
			.key = "bounty.hotfix_daily_limit"sv, .section = SettingSection::Runtime,
			.label = "バグ報告の hotfix の 1 日の上限"sv,
			.description = "採用したバグ報告から修正の委託を自動で起動する数の、プロジェクトごとの 1 日の上限。0 で hotfix を起動しない。"sv,
			.kind = SettingKind::Integer, .db_key = "bounty.hotfix_daily_limit"sv, .default_value = std::int64_t{5}, .editable = true, .min_value = 0,
			.max_value = 100,
		},
		{
			.key = "runtime.mention_user_id"sv, .section = SettingSection::Runtime,
			.label = "メンション先ユーザ ID"sv,
			.description = "人間の判断を仰ぐときにメンションする相手。 空ならメンションしない。"sv,
			.kind = SettingKind::String, .db_key = "admin.mention_user_id"sv, .editable = true,
		},
		{
			.key = "runtime.cron_job_overrides"sv, .section = SettingSection::Runtime,
			.label = "cron ジョブの呼び出し先上書き"sv,
			.description = "内部 cron の job 名 → delegation call 名の対応表。 追加・削除は専用 UI で行う。"sv,
			.kind = SettingKind::Json, .db_key = "admin.cron_job_overrides"sv, .default_value = EmptyMap{}, .managed_by = "設定 > cron ジョブ"sv,
		},
		{
			.key = "runtime.cost_mode"sv, .section = SettingSection::Runtime,
			.label = "コスト集計モード"sv,
			.description = "コスト worker の動作モード識別子。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_COST_MODE"sv,
		},
		{
			.key = "runtime.cost_feed_log"sv, .section = SettingSection::Runtime,
			.label = "コストフィードのログ"sv,
			.description = "コストフィードの読み出し元ログファイル。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_COST_FEED_LOG"sv,
		},
		{
			.key = "cost.owner_claude_statusline_file"sv, .section = SettingSection::Runtime,
			.label = "本人の Claude 利用枠 (statusLine) ファイル"sv,
			.description = "本人の端末で公式 Claude Code の statusLine が書き出す 5H / 週間枠のスナップショット (JSON) の絶対パス。 秘密は含まない。 CONCORDIA_OWNER_CLAUDE_VIEW_TOKEN_FILE と両方を絶対パスで設定したときだけ有効。 未設定なら未計測。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_OWNER_CLAUDE_STATUSLINE_FILE"sv,
		},
		{
			.key = "cost.owner_claude_view_token_file"sv, .section = SettingSection::Runtime,
			.label = "本人の Claude 利用枠の表示トークンファイル"sv,
			.description = "本人の Claude 利用枠を表示する loopback 要求の認証トークン (64 桁の hex) を保存したファイルの絶対パス。 ファイルの中身は秘密で、 値そのものは設定にも API にも出さない。 本人以外が読める権限にしない。 未設定なら表示しない。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_OWNER_CLAUDE_VIEW_TOKEN_FILE"sv,
		},
		{
			.key = "runtime.cloud_config_file"sv, .section = SettingSection::Runtime,
			.label = "クラウド実行の設定ファイル"sv,
			.description = "クラウド実行の対象 (送り先) を定義する設定ファイルのパス。 未設定ならクラウド実行の対象は無い。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CLOUD_CONFIG_FILE"sv,
		},
		{
			.key = "runtime.cloud_aws_config_file"sv, .section = SettingSection::Runtime,
			.label = "AWS 実行の設定ファイル"sv,
			.description = "AWS 実行 (Excubitor の拠点) の割り当て (子会社・リポジトリ・実行先) を定義する設定ファイルのパス。 未設定なら AWS 実行の割り当ては無い。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CLOUD_AWS_CONFIG_FILE"sv,
		},
		{
			.key = "runtime.cloud_git_root"sv, .section = SettingSection::Runtime,
			.label = "クラウド Git 返却の置き場所"sv,
			.description = "クラウド実行の成果を Git で受け取る置き場所 (絶対パス)。 未設定ならクラウド作業ルート配下の git-return を使う。 受け口の listener を立てるときは必須。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CLOUD_GIT_ROOT"sv,
		},
		{
			.key = "runtime.cloud_git_public_host"sv, .section = SettingSection::Runtime,
			.label = "クラウド Git 受け口の公開ホスト"sv,
			.description = "クラウド実行が成果を push する Git 受け口の公開ホスト名 (Cloudflare Tunnel)。 受け口を立てるときは必須。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CLOUD_GIT_PUBLIC_HOST"sv,
		},
		{
			.key = "runtime.cloud_git_port"sv, .section = SettingSection::Runtime,
			.label = "クラウド Git 受け口の待受ポート"sv,
			.description = "Git 受け口の listener が待ち受けるローカルポート (1024〜65535)。 受け口を立てるときは必須。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_CLOUD_GIT_PORT"sv,
		},
		{
			.key = "runtime.cloud_git_access_team"sv, .section = SettingSection::Runtime,
			.label = "クラウド Git 受け口の Access team"sv,
			.description = "Git 受け口を守る Cloudflare Access の team domain。 受け口を立てるときは必須 (未認証の fallback は無い)。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CLOUD_GIT_ACCESS_TEAM"sv,
		},
		{
			.key = "runtime.cloud_git_access_aud"sv, .section = SettingSection::Runtime,
			.label = "クラウド Git 受け口の Access audience"sv,
			.description = "Git 受け口用の Cloudflare Access アプリの AUD。 受け口を立てるときは必須。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CLOUD_GIT_ACCESS_AUD"sv,
		},
		{
			.key = "runtime.cloud_observation_enabled"sv, .section = SettingSection::Runtime,
			.label = "クラウド実行の観測"sv,
			.description = "クラウド実行の観測 (成果物の受け取りとフォーラム連携) を有効にする。 true のときだけ有効。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_CLOUD_OBSERVATION_ENABLED"sv, .default_value = false,
		},
		{
			.key = "runtime.cloud_observation_url"sv, .section = SettingSection::Runtime,
			.label = "観測の受け口 URL"sv,
			.description = "クラウド実行が観測結果を返す Tailscale 上の http URL (パス無し、ポートは成果物受け口と同じ)。 未設定なら観測ホストの指定から組み立てる。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CLOUD_OBSERVATION_URL"sv,
		},
		{
			.key = "runtime.cloud_observation_host"sv, .section = SettingSection::Runtime,
			.label = "観測の受け口ホスト"sv,
			.description = "観測の受け口 URL を指定しないとき、 tailscale と書くとこの PC の Tailscale アドレスを使う。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CLOUD_OBSERVATION_HOST"sv,
		},
		{
			.key = "runtime.artifact_port"sv, .section = SettingSection::Runtime,
			.label = "成果物受け口のポート"sv,
			.description = "クラウド実行の成果物を受け取る受け口のポート。 観測を有効にするときは必須。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_ARTIFACT_PORT"sv,
		},
		{
			.key = "runtime.artifact_root"sv, .section = SettingSection::Runtime,
			.label = "成果物の保存先"sv,
			.description = "クラウド実行から受け取った成果物を置くディレクトリ。 観測を有効にするときは必須。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_ARTIFACT_ROOT"sv,
		},
		{
			.key = "runtime.cloud_kick_interval_sec"sv, .section = SettingSection::Runtime,
			.label = "クラウド実行の自動キック間隔 (秒)"sv,
			.description = "クラウド実行のバッチを定期的に進める間隔。 60 秒未満は 60 秒に切り上げる。 クラウド実行の設定ファイルが無いときは動かない。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_CLOUD_KICK_INTERVAL_SEC"sv, .default_value = std::int64_t{180},
		},
		{
			.key = "runtime.instructions_public_host"sv, .section = SettingSection::Runtime,
			.label = "指令ブリッジの公開ホスト"sv,
			.description = "/v1/instructions を Cloudflare Tunnel で公開するホスト名。 この Host 宛てとトンネル経由の要求は専用の鍵 (下の項目) を必須にし、 登録と状態確認は拒否する。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_INSTRUCTIONS_PUBLIC_HOST"sv,
		},
		{
			.key = "agent_instructions.intake_token"sv, .section = SettingSection::Runtime,
			.label = "指令ブリッジの公開経由の鍵"sv,
			.description = "公開経由 (cc-playtest.ai-run-do.com) の GET /v1/instructions・POST /v1/instructions/:id/ack・/result に求める鍵。 x-excubitor-token があればそれと、 無ければ Authorization の値と比べる。 このパスは Cloudflare Access を Bypass にしてあり、 認証はこの鍵だけ。 Muse と dots で共用の 1 本で、 値は空白なし 32 文字以上なら形は問わない (サービストークンの JSON 1 行である必要はない)。 ローテーション時は Cc・Muse・dots・Ingenium を同時に直す。 一致しない・無い要求は本文を読まずに 401。 未設定のあいだは公開経由を全部 401 で断る (loopback は鍵なしで使える)。 schema_meta に secret-box で暗号化して保存され、 API には実値を返さない。 漏れたらここで差し替えると古い鍵は即無効になる。"sv,
			.kind = SettingKind::Secret, .db_key = "agent_instructions.intake_token"sv, .db_store = SettingStore::Meta, .editable = true,
			.pattern = StringPattern{R"re(^\S{32,}$)re"sv, "空白を含まない 32 文字以上"sv, is_long_token},
		},
		{
			.key = "runtime.conflux_url"sv, .section = SettingSection::Runtime,
			.label = "Conflux のベース URL"sv,
			.description = "ビルド・統合の通知を送る Conflux のベース URL。 loopback の HTTP か HTTPS だけ。 URL か鍵 (下の項目) が未設定なら配送は止まる。"sv,
			.kind = SettingKind::String, .env_name = "CONFLUX_URL"sv,
		},
		{
			.key = "runtime.conflux_hook_token"sv, .section = SettingSection::Runtime,
			.label = "Conflux への通知の鍵"sv,
			.description = "Conflux の /api/hooks/build-events・/api/hooks/integration に Authorization: Bearer で付ける共有鍵 (Conflux 側と同じ値)。 API には実値を返さない。"sv,
			.kind = SettingKind::Secret, .env_name = "CONFLUX_HOOK_TOKEN"sv,
		},
		{
			.key = "runtime.orbis_vinculum_token"sv, .section = SettingSection::Runtime,
			.label = "Orbis Vinculum のトークン"sv,
			.description = "セッションから人間指定のページを操作するとき、Orbis の Vinculum へ接続する認証トークン。 API には実値を返さない。"sv,
			.kind = SettingKind::Secret, .env_name = "ORBIS_VINCULUM_TOKEN"sv,
		},
	};
}

} // namespace concordia::settings
