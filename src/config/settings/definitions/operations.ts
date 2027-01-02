/**
 * ワークフロー・PR キュー・連合・runtime 制御の設定定義。
 *
 * runtime 制御 (チャットミュート・予算等) は DB (`schema_meta`) が正本で env を持たない。
 * ワークフロー有効化フラグ (`workflow.*`) は別 PR で追加されるため**ここでは定義しない**
 * (レジストリは後からキーを足せる形にしてある)。
 */

import type { SettingDefinition } from "../types.js";
import { BOUNTY_HOTFIX_DAILY_LIMIT_KEY, DEFAULT_BOUNTY_HOTFIX_DAILY_LIMIT } from "../../../bounty/hotfix-settings.js";
import { KAIZEN_CLOUD_LIMIT_KEY, KAIZEN_DEFAULT_CLOUD_LIMIT, KAIZEN_MAX_CLOUD_LIMIT } from "../../../scheduler/agent-jobs/kaizen-settings.js";

function envBoolean(
  key: string,
  section: SettingDefinition["section"],
  label: string,
  envName: string,
  defaultValue: boolean,
  description: string,
): SettingDefinition {
  return { key, section, label, description, kind: "boolean", envName, dbKey: null, defaultValue, editable: false };
}

function envInteger(
  key: string,
  section: SettingDefinition["section"],
  label: string,
  envName: string,
  defaultValue: number | null,
  description: string,
): SettingDefinition {
  return { key, section, label, description, kind: "integer", envName, dbKey: null, defaultValue, editable: false };
}

function envString(
  key: string,
  section: SettingDefinition["section"],
  label: string,
  envName: string,
  defaultValue: string | null,
  description: string,
): SettingDefinition {
  return { key, section, label, description, kind: "string", envName, dbKey: null, defaultValue, editable: false };
}

export const WORKFLOW_SETTINGS: readonly SettingDefinition[] = [
  {
    key: "workflow.reaction_enabled",
    section: "workflow",
    label: "リアクションワークフロー",
    description: "絵文字リアクションで処理を起動する仕組みを有効にする。",
    kind: "boolean",
    envName: "CONCORDIA_REACTION_WORKFLOW",
    dbKey: "admin.reaction_workflow_enabled",
    defaultValue: false,
    editable: true,
  },
  {
    key: "workflow.cc_enabled",
    section: "workflow",
    label: "Cc ワークフロー",
    description: "Cc 側のワークフロー処理を有効にする。",
    kind: "boolean",
    envName: "CONCORDIA_CC_WORKFLOW",
    dbKey: "admin.cc_workflow_enabled",
    defaultValue: false,
    editable: true,
  },
  {
    key: "workflow.revisor_auto_submit_enabled",
    section: "workflow",
    label: "Revisor 自動提出",
    description: "セッション終了時に作業ブランチを Revisor の local PR として自動提出する。 既定 ON (レビュー発火が黙って消えないようにするため)。",
    kind: "boolean",
    envName: null,
    dbKey: "admin.revisor_auto_submit_enabled",
    defaultValue: true,
    editable: true,
  },
  {
    key: "workflow.reaction_action_policies",
    section: "workflow",
    label: "アクション別ポリシー (子会社可否/要求権限)",
    description: "リアクションアクションごとの子会社での可否と要求権限の上書き。 編集は専用 UI で行う。",
    kind: "json",
    envName: null,
    dbKey: "admin.reaction_action_policies",
    defaultValue: {},
    editable: false,
    managedBy: "設定 > リアクションワークフロー",
  },
  {
    key: "workflow.reaction_emoji_overrides",
    section: "workflow",
    label: "絵文字 → アクション対応",
    description: "リアクション絵文字と起動アクションの対応表。 対応の追加・削除は専用 UI で行う。",
    kind: "json",
    envName: null,
    dbKey: "admin.reaction_emoji_overrides",
    defaultValue: {},
    editable: false,
    managedBy: "設定 > リアクションワークフロー",
  },
  // デイリーゴール自走 (spec/feature/daily-goal-run.md)。 値は scheduler が tick ごとに都度解決する。
  {
    key: "daily_goal.checkpoint_minutes",
    section: "workflow",
    label: "デイリーゴールの確認間隔 (分)",
    description: "専用セッションの進み具合を確認する間隔。 確認は Goal & Go の予算を戻す唯一の契機になる。",
    kind: "integer",
    envName: null,
    dbKey: "admin.daily_goal_checkpoint_minutes",
    defaultValue: 60,
    editable: true,
    minValue: 5,
    maxValue: 1440,
  },
  {
    key: "daily_goal.day_boundary",
    section: "workflow",
    label: "デイリーゴールの業務日の境界 (締切)",
    description: "業務日の区切り。 この時刻から翌日のこの時刻までを 1 日とし、 翌日のこの時刻を締切として走っているゴールを止め、 日のまとめを Memoria の日記とノートへ記載する。",
    kind: "string",
    envName: null,
    dbKey: "admin.daily_goal_day_boundary",
    defaultValue: "04:00",
    editable: true,
    stringPattern: "^([01]?\\d|2[0-3]):[0-5]\\d$",
    stringPatternDescription: "HH:MM (24 時間表記)",
  },
  {
    key: "daily_goal.reminder_time",
    section: "workflow",
    label: "デイリーゴールの通知時刻",
    description: "この時刻までにその日のゴール・下書き・「目標なし」が 1 件も無ければ、 デイリーゴールチャンネルへ 1 回だけ通知する。",
    kind: "string",
    envName: null,
    dbKey: "admin.daily_goal_reminder_time",
    defaultValue: "09:00",
    editable: true,
    stringPattern: "^([01]?\\d|2[0-3]):[0-5]\\d$",
    stringPatternDescription: "HH:MM (24 時間表記)",
  },
  envString("workflow.rwf_plugin_path", "workflow", "RWF 旧プラグインパス（廃止）", "CONCORDIA_RWF_PLUGIN_PATH", null, "互換表示のみ。外部コードは読み込まれません。ローカルスキルとリアクションWFの定義データを使用してください。"),
  envString("workflow.mode", "workflow", "ワークフローモード", "CONCORDIA_WORKFLOW_MODE", null, "workflow worker プロセスの動作モード識別子。"),
  envString("workflow.director_impl_call_name", "workflow", "Director 実装委託テンプレ", "CONCORDIA_DIRECTOR_IMPL_CALL_NAME", "sonnet-mid", "Director 巡回が実装工程の委託に使う call name。"),
  envString("workflow.director_ask_call_name", "workflow", "Director 問診委託テンプレ", "CONCORDIA_DIRECTOR_ASK_CALL_NAME", "sonnet-ask", "Director 巡回が人間への問いを組み立てさせる読み取り専用セッションの call name。"),
  envString("workflow.curiosity_call_name", "workflow", "散歩セッション委託テンプレ", "CONCORDIA_CURIOSITY_CALL_NAME", "sonnet-walk", "散歩セッションが読み取り専用の投稿に使う call name。"),
  {
    // タスクワークフロー v3.0 で Actio がタスク本文・状態の正本になったため、 repo ごとの
    // 投入先を env で持つ (actio-binding.ts が読む JSON 配列)。 中身は project / owner /
    // token 名といった環境固有の識別子なので、 `secret` にして API へ実値を出さない
    // ("設定されているか" だけが分かればよい)。 kind: "json" は map 前提で配列を空に潰す。
    key: "workflow.actio_task_bindings",
    section: "workflow",
    label: "Actio タスク投入先バインディング",
    description:
      "リポジトリごとの Actio 投入先 (repoPath / project / projectId / ownerId / tokenEnv / "
      + "subsidiaryId / teamId) の JSON 配列。 本社のローカル個人運用は Actio 登録から自動解決するため省略可能。 明示設定の変更には再起動が要る。",
    kind: "secret",
    envName: "CONCORDIA_ACTIO_TASK_BINDINGS",
    dbKey: null,
    defaultValue: null,
    editable: false,
  },
  // Conflux (Cf) への合流通知の hook (src/conflux/config.ts)。 URL とトークンの両方があるときだけ通知する。
  {
    key: "workflow.conflux_url",
    section: "workflow",
    label: "Conflux の接続先",
    description:
      "合流・ビルド通知を送る Conflux の base URL。 https、 または loopback の http だけ受ける (それ以外は起動時に拒否)。"
      + " Conflux のトークンと両方あるときだけ通知する。 変更には再起動が要る。",
    kind: "string",
    envName: "CONFLUX_URL",
    dbKey: null,
    defaultValue: null,
    editable: false,
  },
  {
    key: "workflow.conflux_hook_token",
    section: "workflow",
    label: "Conflux の hook トークン",
    description: "Conflux の hook を呼ぶときのトークン。 Conflux の接続先と両方あるときだけ通知する。 API には実値を返さない。 変更には再起動が要る。",
    kind: "secret",
    envName: "CONFLUX_HOOK_TOKEN",
    dbKey: null,
    defaultValue: null,
    editable: false,
  },
] as const;

export const PR_QUEUE_SETTINGS: readonly SettingDefinition[] = [
  envBoolean("pr_queue.reconcile_enabled", "pr-queue", "PR 突合を有効化", "CONCORDIA_PR_RECONCILE_ENABLED", false, "登録済み PR の状態を GitHub と突き合わせる。"),
  envInteger("pr_queue.reconcile_min", "pr-queue", "PR 突合の間隔 (分)", "CONCORDIA_PR_RECONCILE_MIN", null, "突合の実行間隔。"),
  envBoolean("pr_queue.full_sync_enabled", "pr-queue", "PR 全件同期を有効化", "CONCORDIA_PR_FULL_SYNC_ENABLED", false, "Organization の PR を全件取得して同期する。"),
  envInteger("pr_queue.full_sync_min", "pr-queue", "全件同期の間隔 (分)", "CONCORDIA_PR_FULL_SYNC_MIN", null, "全件同期の実行間隔。"),
  envInteger("pr_queue.full_sync_limit", "pr-queue", "全件同期の取得上限", "CONCORDIA_PR_FULL_SYNC_LIMIT", null, "1 回の同期で取得する PR 数の上限。"),
  envString("pr_queue.sync_owner", "pr-queue", "同期対象の owner", "CONCORDIA_PR_SYNC_OWNER", null, "同期対象の GitHub owner。 未設定ならワークスペースの Organization に従う。"),
  // 旧 `pr_queue.revisor_token` (env CONCORDIA_REVISOR_TOKEN) は廃止。 Revisor は変更系を
  // workflow token 1 本で認可するので、 別トークンは存在しない。
  {
    key: "pr_queue.revisor_workflow_token",
    section: "pr-queue",
    label: "Revisor ワークフロートークン",
    description:
      "local PR の提出・マージ・再審査に使う Revisor のトークン。 正本は DB (revisor_config) "
      + "で、 secret-box 暗号化して保存する。 env からは読まない。 API には実値を返さない。",
    kind: "secret",
    envName: null,
    dbKey: "workflow_token_enc",
    dbStore: "revisor",
    defaultValue: null,
    editable: false,
    managedBy: "設定 > Revisor",
  },
  // デプロイ反映通知 (service.deployed) の webhook。 project registry の deploy_notify は
  // 名前 (discord / slack) だけを持ち、 URL 本体はここで各 chat store に secret-box 暗号化して保存する。
  // env からは読まない ([[feedback-secret-single-source-not-env]])。
  {
    key: "deploy_notify.webhook_discord",
    section: "deploy-notify",
    label: "デプロイ通知 Discord webhook",
    description:
      "project registry の deploy_notify で kind=discord, target=discord を指定したときに使う"
      + " Discord incoming webhook URL。 正本は DB (discord_config) で secret-box 暗号化。",
    kind: "secret",
    envName: null,
    dbKey: "deploy_webhook_url_enc",
    dbStore: "discord",
    defaultValue: null,
    editable: true,
  },
  {
    key: "deploy_notify.webhook_slack",
    section: "deploy-notify",
    label: "デプロイ通知 Slack webhook",
    description:
      "project registry の deploy_notify で kind=slack, target=slack を指定したときに使う"
      + " Slack incoming webhook URL。 正本は DB (slack_config) で secret-box 暗号化。",
    kind: "secret",
    envName: null,
    dbKey: "deploy_webhook_url_enc",
    dbStore: "slack",
    defaultValue: null,
    editable: true,
  },
  // AI プレイテスト感想 (spec/feature/playtest-review-notify.md) の Slack 宛先。 送り手 (Ingenium) は
  // URL を持たず、 ここで slack store に secret-box 暗号化して保存した URL を配送時にだけ復号する。
  {
    key: "playtest_notify.webhook_slack",
    section: "playtest-notify",
    label: "AI プレイテスト通知 Slack webhook",
    description:
      "Ingenium の AI プレイテスト感想を投稿する Slack incoming webhook URL。 正本は DB (slack_config) で"
      + " secret-box 暗号化。 未設定なら Slack へは投稿しない。",
    kind: "secret",
    envName: null,
    dbKey: "playtest_webhook_url_enc",
    dbStore: "slack",
    defaultValue: null,
    editable: true,
  },
  // 受け口 (POST /v1/events/playtest-review) 専用の鍵 (spec/feature/playtest-review-notify.md — 認証)。
  // 公開入口 (cc-playtest) から届く外部の送り手 (Muse) 用。 デプロイ通知と共有の excubitor_dispatch_token とは分ける。
  {
    key: "playtest_notify.intake_token",
    section: "playtest-notify",
    label: "AI プレイテスト受け口の鍵",
    description:
      "POST /v1/events/playtest-review の x-excubitor-token に求める受け口専用の鍵 (32 文字以上の乱数)。 設定するとこの鍵と一致しない要求は"
      + " 本文を読まずに 401。 未設定ならデプロイ通知と共有の鍵 (無ければ loopback 運用だけ通す) の従来どおり。"
      + " schema_meta に secret-box で暗号化して保存され、 API には実値を返さない。 漏れたらここで差し替えると古い鍵は即無効になる。",
    kind: "secret",
    envName: null,
    dbKey: "playtest_notify.intake_token",
    dbStore: "meta",
    defaultValue: null,
    editable: true,
    stringPattern: "^\\S{32,}$",
    stringPatternDescription: "空白を含まない 32 文字以上",
  },
  {
    key: "playtest_notify.slack_channel_id",
    section: "playtest-notify",
    label: "AI プレイテスト動画の Slack チャンネル",
    description:
      "run の動画が付いた AI プレイテスト感想を、 Slack Bot (「Slack」の Bot トークン) で動画ごと投稿する Slack チャンネル ID。"
      + " incoming webhook はファイルを運べないため、 動画を Slack に載せるときだけ使う。 未設定なら動画付きの run も Slack へは投稿文だけを webhook で送る。",
    kind: "string",
    envName: null,
    dbKey: "playtest_notify.slack_channel_id",
    dbStore: "meta",
    defaultValue: null,
    editable: true,
  },
  {
    key: "playtest_notify.tabula_enabled",
    section: "playtest-notify",
    label: "AI プレイテスト感想を Tabula にも投稿する",
    description:
      "ON にすると、 Discord / Slack と同じ投稿文を Tabula に共有ページとして載せる (同じ run は 1 ページ)。"
      + " 接続先と取り込みトークンは「兄弟サービス」の Tabula の設定 (技術相談と共用) を使う。 未設定なら失敗として返す。",
    kind: "boolean",
    envName: null,
    dbKey: "playtest_notify.tabula_enabled",
    dbStore: "meta",
    defaultValue: false,
    editable: true,
  },
  {
    key: "playtest_notify.muse_relay_enabled",
    section: "playtest-notify",
    label: "Muse の試遊結果を中継する",
    description:
      "ON (既定) なら、 Muse が playtest 指令の result の detail.review に入れた感想を Voluptas へ保存し (「兄弟サービス」の Voluptas の設定)、"
      + " 記録 ID を付けて上と同じ宛先へ告知する。 OFF にすると新しい結果の中継と再試行を止める (指令の受付は変わらない)。",
    kind: "boolean",
    envName: null,
    dbKey: "playtest_notify.muse_relay_enabled",
    dbStore: "meta",
    defaultValue: true,
    editable: true,
  },
] as const;

/**
 * GitHub Issue ワークフロー (Cc ラベル → 修正 → 審査 → GitHub PR)。
 * @implements spec/feature/github-issue-workflow.md — 設定
 */
export const GITHUB_ISSUE_SETTINGS: readonly SettingDefinition[] = [
  {
    key: "github.issue_label",
    section: "github",
    label: "起動ラベル",
    description: "この名前のラベルが Issue に付いたら修正ワークフローを起動する。 既定 `Cc`。",
    kind: "string",
    envName: "CONCORDIA_GITHUB_ISSUE_LABEL",
    dbKey: "github.issue_label",
    defaultValue: "Cc",
    editable: true,
  },
  {
    key: "github.trusted_actors",
    section: "github",
    label: "信頼実行者 (GitHub login)",
    description:
      "追加の確認なしで修正を走らせてよい GitHub アカウント。 ここに載らない相手の Issue は"
      + " 握り潰さず、 人間の承認待ちとして止める (承認インボックスと設定画面にボタンが出る)。"
      + " **空 = 全件が承認待ち**。 Issue は誰でも立てられるので、 ここを開けた分だけ無確認で動く。",
    kind: "string-list",
    envName: "CONCORDIA_GITHUB_TRUSTED_ACTORS",
    dbKey: "github.trusted_actors",
    defaultValue: [],
    editable: true,
    listEnvFormat: "comma-or-newline",
  },
  {
    key: "github.poll_interval_min",
    section: "github",
    label: "取りこぼしポーリング間隔 (分)",
    description: "webhook が届かなかった Issue を拾い直す間隔。 webhook が主、 これは保険。",
    kind: "integer",
    envName: "CONCORDIA_GITHUB_POLL_MIN",
    dbKey: "github.poll_interval_min",
    defaultValue: 5,
    minValue: 1,
    maxValue: 1440,
    editable: true,
  },
  {
    key: "github.base_branch",
    section: "github",
    label: "GitHub PR の base",
    description: "作成する Pull Request の取り込み先ブランチ。",
    kind: "string",
    envName: "CONCORDIA_GITHUB_BASE_BRANCH",
    dbKey: "github.base_branch",
    defaultValue: "main",
    editable: true,
  },
  {
    key: "github.fix_call_name",
    section: "github",
    label: "起動する委託テンプレ",
    description: "Issue の修正を委ねる delegation template の call name。",
    kind: "string",
    envName: "CONCORDIA_GITHUB_FIX_CALL_NAME",
    dbKey: "github.fix_call_name",
    defaultValue: "github-issue-fix",
    editable: true,
  },
  {
    key: "github.webhook_secret",
    section: "github",
    label: "webhook secret",
    description:
      "GitHub webhook の署名 (X-Hub-Signature-256) を検証する秘密。 正本は DB (github_config) で"
      + " secret-box 暗号化して保存する。 **リポジトリごとに持つのが正**で、 このキーはリポジトリ別が"
      + " 無いときのフォールバック (移行用)。 どちらも未設定の間 webhook は 503 で全拒否する。",
    kind: "secret",
    envName: null,
    dbKey: "webhook_secret_enc",
    dbStore: "github",
    defaultValue: null,
    editable: false,
    managedBy: "設定 > GitHub Issue ワークフロー",
  },
] as const;

/** dots 専用の入口 (spec/feature/cdgd-management.md CC-MGMT-07)。 再起動で反映する。 */
export const MANAGEMENT_SETTINGS: readonly SettingDefinition[] = [
  envBoolean("management.listen_enabled", "management", "dots 専用の入口を立てる", "CONCORDIA_MANAGEMENT_LISTEN", false, "リモート PC の dots から 6 操作だけを受ける listener を起動する。 既定 OFF。"),
  envString("management.listen_host", "management", "入口の bind ホスト", "CONCORDIA_MANAGEMENT_LISTEN_HOST", null, "入口の待ち受けアドレス。 未設定は 127.0.0.1。 Tailscale のアドレスを指定して使う。"),
  envInteger("management.listen_port", "management", "入口のポート", "CONCORDIA_MANAGEMENT_LISTEN_PORT", null, "入口のポート。 有効時は必須 (暗黙の既定ポートで外部面を立てない)。"),
  envString("management.public_host", "management", "入口の公開ホスト名", "CONCORDIA_MANAGEMENT_PUBLIC_HOST", null, "Cloudflare Tunnel で公開するホスト名。 この Host 宛ての要求は Access の JWT を必須にする。 設定時は team / aud も必須。"),
  envString("management.cf_access_team_domain", "management", "Access の team domain", "CONCORDIA_MANAGEMENT_CF_ACCESS_TEAM_DOMAIN", null, "https://<team>.cloudflareaccess.com。 未設定なら Excubitor runtime-config の cloudflareAccess.teamDomain を使う。"),
  envString("management.cf_access_aud", "management", "Access の audience tag", "CONCORDIA_MANAGEMENT_CF_ACCESS_AUD", null, "入口用 Access アプリの AUD。 未設定なら Excubitor runtime-config の cloudflareAccess.audience を使う。"),
] as const;

export const FEDERATION_SETTINGS: readonly SettingDefinition[] = [
  envBoolean("federation.listen_enabled", "federation", "本社 listener を立てる", "CONCORDIA_FEDERATION_LISTEN", false, "拠点からの接続を受ける連合 listener を起動する。 既定 OFF (opt-in)。"),
  envBoolean("federation.inquiry_accept", "federation", "拠点間ワンショット調査を受ける", "CONCORDIA_FEDERATION_INQUIRY_ACCEPT", false, "1 のとき他拠点からの調査依頼で、 この PC の作業ルート配下に読み取り専用の claude -p を動かす。 既定 OFF。 別アカウント (API キー) で動かせるまでは 1 にしても調査を断り、 受付ログだけ残す (spec/feature/federation-link.md SPEC-FED-INQUIRY)。"),
  envBoolean("federation.site_mirror", "federation", "拠点のセッションを本社へ映す", "CONCORDIA_FEDERATION_SITE_MIRROR", false, "拠点で動かす設定。 1 のときだけ、 拠点で起動したセッションの会話を本社の Session フォーラムへ映す。 既定 OFF (拠点の持ち主が有効にしたときだけ)。 映す本文は秘密情報を伏せてから送る (spec/feature/federation-link.md SPEC-FED-SITE-SESSION-MIRROR)。"),
  envBoolean("federation.allow_any_remote", "federation", "listener の接続元を制限しない", "CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE", false, "1 のとき loopback・tailnet 以外からの接続も受ける。 TLS 前段 (逆プロキシ) で守る構成だけで使う。"),
  envString("federation.listen_host", "federation", "listener の bind ホスト", "CONCORDIA_FEDERATION_LISTEN_HOST", null, "連合 listener の待ち受けアドレス。"),
  envInteger("federation.listen_port", "federation", "listener のポート", "CONCORDIA_FEDERATION_LISTEN_PORT", null, "連合 listener のポート。 listener 有効時は必須 (暗黙の既定ポートで外部面を立てない)。"),
  envString("federation.hq_url", "federation", "本社 URL (拠点ロール)", "CONCORDIA_FEDERATION_HQ_URL", null, "拠点が接続する本社の wss:// URL。 未設定なら拠点クライアントは起動しない。"),
  envString("federation.site_id", "federation", "拠点 ID", "CONCORDIA_FEDERATION_SITE_ID", null, "この拠点の識別子。"),
  {
    key: "federation.site_token",
    section: "federation",
    label: "拠点トークン",
    description: "拠点が本社へ接続するときの認証トークン。 API には実値を返さない。",
    kind: "secret",
    envName: "CONCORDIA_FEDERATION_SITE_TOKEN",
    dbKey: null,
    defaultValue: null,
    editable: false,
  },
  envInteger("federation.outbox_max_rows", "federation", "outbox の上限行数", "CONCORDIA_FEDERATION_OUTBOX_MAX", 10_000, "拠点別 outbox の上限。 超過は最古から破棄。"),
  envInteger("federation.outbox_ttl_sec", "federation", "outbox の TTL (秒)", "CONCORDIA_FEDERATION_OUTBOX_TTL_SEC", 604_800, "outbox エントリの保持期間。 超過は破棄。"),
] as const;

export const RUNTIME_SETTINGS: readonly SettingDefinition[] = [
  {
    key: KAIZEN_CLOUD_LIMIT_KEY,
    section: "runtime",
    label: "日次カイゼンの Cloud 投入上限",
    description: "dots の日次カイゼン回答 1 件から Codex Cloud に自動投入する提案の上限です。",
    kind: "integer",
    envName: null,
    dbKey: KAIZEN_CLOUD_LIMIT_KEY,
    defaultValue: KAIZEN_DEFAULT_CLOUD_LIMIT,
    editable: true,
    minValue: 1,
    maxValue: KAIZEN_MAX_CLOUD_LIMIT,
  },
  {
    key: "runtime.codex_model_catalog_executable",
    section: "runtime",
    label: "codex のモデル一覧を取る実行ファイル",
    description: "日次のモデル一覧の更新で codex のモデル一覧を読むときに使う実行ファイルのパス。 未設定なら自動で探す。",
    kind: "string",
    envName: "CONCORDIA_CODEX_MODEL_CATALOG_EXECUTABLE",
    dbKey: null,
    defaultValue: null,
    editable: false,
  },
  {
    key: "runtime.chat_muted",
    section: "runtime",
    label: "チャット投稿をミュート",
    description: "ON の間、 Cc からのチャット投稿を止める。 既定 ON。",
    kind: "boolean",
    envName: null,
    dbKey: "admin.chat_muted",
    defaultValue: true,
    editable: true,
  },
  {
    key: "runtime.rules_enabled",
    section: "runtime",
    label: "rule engine を有効化",
    description: "rule engine による自動処理を有効にする。 既定 OFF。",
    kind: "boolean",
    envName: null,
    dbKey: "admin.rules_enabled",
    defaultValue: false,
    editable: true,
  },
  {
    key: "runtime.lictor_mode",
    section: "runtime",
    label: "Lictor 実行モード",
    description: "auto / dev / prod。 dev はチェックアウトの dist、 prod は配布 exe を使う。",
    kind: "enum",
    envName: null,
    dbKey: "admin.lictor_mode",
    defaultValue: "auto",
    editable: true,
    enumValues: ["auto", "dev", "prod"],
  },
  {
    key: "runtime.lictor_dev_path",
    section: "runtime",
    label: "Lictor dev パス",
    description: "dev モードで使う Lictor チェックアウトの場所。",
    kind: "string",
    envName: null,
    dbKey: "admin.lictor_dev_path",
    defaultValue: null,
    editable: true,
  },
  {
    key: "runtime.lictor_prod_exe",
    section: "runtime",
    label: "Lictor prod 実行ファイル",
    description: "prod モードで使う Lictor 実行ファイル。",
    kind: "string",
    envName: null,
    dbKey: "admin.lictor_prod_exe",
    defaultValue: null,
    editable: true,
  },
  {
    key: "runtime.daily_token_budget",
    section: "runtime",
    label: "1 日のトークン予算",
    description: "0 で無制限。 超過時の扱いはコスト機能側の判断に従う。",
    kind: "integer",
    envName: null,
    dbKey: "admin.daily_token_budget",
    defaultValue: 0,
    editable: true,
    minValue: 0,
  },
  // バグ報告の hotfix (spec/feature/bug-bounty.md §6)。 プロジェクトごとの 1 日の起動上限。 0 で hotfix を止める。
  {
    key: BOUNTY_HOTFIX_DAILY_LIMIT_KEY,
    section: "runtime",
    label: "バグ報告の hotfix の 1 日の上限",
    description: "採用したバグ報告から修正の委託を自動で起動する数の、プロジェクトごとの 1 日の上限。0 で hotfix を起動しない。",
    kind: "integer",
    envName: null,
    dbKey: BOUNTY_HOTFIX_DAILY_LIMIT_KEY,
    defaultValue: DEFAULT_BOUNTY_HOTFIX_DAILY_LIMIT,
    editable: true,
    minValue: 0,
    maxValue: 100,
  },
  {
    key: "runtime.mention_user_id",
    section: "runtime",
    label: "メンション先ユーザ ID",
    description: "人間の判断を仰ぐときにメンションする相手。 空ならメンションしない。",
    kind: "string",
    envName: null,
    dbKey: "admin.mention_user_id",
    defaultValue: null,
    editable: true,
  },
  {
    key: "runtime.cron_job_overrides",
    section: "runtime",
    label: "cron ジョブの呼び出し先上書き",
    description: "内部 cron の job 名 → delegation call 名の対応表。 追加・削除は専用 UI で行う。",
    kind: "json",
    envName: null,
    dbKey: "admin.cron_job_overrides",
    defaultValue: {},
    editable: false,
    managedBy: "設定 > cron ジョブ",
  },
  {
    key: "runtime.cost_mode",
    section: "runtime",
    label: "コスト集計モード",
    description: "コスト worker の動作モード識別子。",
    kind: "string",
    envName: "CONCORDIA_COST_MODE",
    dbKey: null,
    defaultValue: null,
    editable: false,
  },
  {
    key: "runtime.cost_feed_log",
    section: "runtime",
    label: "コストフィードのログ",
    description: "コストフィードの読み出し元ログファイル。",
    kind: "string",
    envName: "CONCORDIA_COST_FEED_LOG",
    dbKey: null,
    defaultValue: null,
    editable: false,
  },
  // 本人専用の Claude 利用枠 (spec/feature/cost-observability.md)。 どちらも絶対パスで、 両方そろったときだけ有効。 起動時に読む。
  envString("cost.owner_claude_statusline_file", "runtime", "本人の Claude 利用枠 (statusLine) ファイル", "CONCORDIA_OWNER_CLAUDE_STATUSLINE_FILE", null,
    "本人の端末で公式 Claude Code の statusLine が書き出す 5H / 週間枠のスナップショット (JSON) の絶対パス。 秘密は含まない。 CONCORDIA_OWNER_CLAUDE_VIEW_TOKEN_FILE と両方を絶対パスで設定したときだけ有効。 未設定なら未計測。"),
  envString("cost.owner_claude_view_token_file", "runtime", "本人の Claude 利用枠の表示トークンファイル", "CONCORDIA_OWNER_CLAUDE_VIEW_TOKEN_FILE", null,
    "本人の Claude 利用枠を表示する loopback 要求の認証トークン (64 桁の hex) を保存したファイルの絶対パス。 ファイルの中身は秘密で、 値そのものは設定にも API にも出さない。 本人以外が読める権限にしない。 未設定なら表示しない。"),
  // クラウド実行 (spec/feature/cloud-work-runtime.md / cloud-work-git-return.md / cloud-observation.md)。
  // 配備時に env で渡す。 起動時に読むので変更には再起動が要る。
  envString("runtime.cloud_config_file", "runtime", "クラウド実行の設定ファイル", "CONCORDIA_CLOUD_CONFIG_FILE", null,
    "クラウド実行の対象 (送り先) を定義する設定ファイルのパス。 未設定ならクラウド実行の対象は無い。"),
  envString("runtime.cloud_aws_config_file", "runtime", "AWS 実行の設定ファイル", "CONCORDIA_CLOUD_AWS_CONFIG_FILE", null,
    "AWS 実行 (Excubitor の拠点) の割り当て (子会社・リポジトリ・実行先) を定義する設定ファイルのパス。 未設定なら AWS 実行の割り当ては無い。"),
  envString("runtime.cloud_git_root", "runtime", "クラウド Git 返却の置き場所", "CONCORDIA_CLOUD_GIT_ROOT", null,
    "クラウド実行の成果を Git で受け取る置き場所 (絶対パス)。 未設定ならクラウド作業ルート配下の git-return を使う。 受け口の listener を立てるときは必須。"),
  envString("runtime.cloud_git_public_host", "runtime", "クラウド Git 受け口の公開ホスト", "CONCORDIA_CLOUD_GIT_PUBLIC_HOST", null,
    "クラウド実行が成果を push する Git 受け口の公開ホスト名 (Cloudflare Tunnel)。 受け口を立てるときは必須。"),
  envInteger("runtime.cloud_git_port", "runtime", "クラウド Git 受け口の待受ポート", "CONCORDIA_CLOUD_GIT_PORT", null,
    "Git 受け口の listener が待ち受けるローカルポート (1024〜65535)。 受け口を立てるときは必須。"),
  envString("runtime.cloud_git_access_team", "runtime", "クラウド Git 受け口の Access team", "CONCORDIA_CLOUD_GIT_ACCESS_TEAM", null,
    "Git 受け口を守る Cloudflare Access の team domain。 受け口を立てるときは必須 (未認証の fallback は無い)。"),
  envString("runtime.cloud_git_access_aud", "runtime", "クラウド Git 受け口の Access audience", "CONCORDIA_CLOUD_GIT_ACCESS_AUD", null,
    "Git 受け口用の Cloudflare Access アプリの AUD。 受け口を立てるときは必須。"),
  envBoolean("runtime.cloud_observation_enabled", "runtime", "クラウド実行の観測", "CONCORDIA_CLOUD_OBSERVATION_ENABLED", false,
    "クラウド実行の観測 (成果物の受け取りとフォーラム連携) を有効にする。 true のときだけ有効。"),
  envString("runtime.cloud_observation_url", "runtime", "観測の受け口 URL", "CONCORDIA_CLOUD_OBSERVATION_URL", null,
    "クラウド実行が観測結果を返す Tailscale 上の http URL (パス無し、ポートは成果物受け口と同じ)。 未設定なら観測ホストの指定から組み立てる。"),
  envString("runtime.cloud_observation_host", "runtime", "観測の受け口ホスト", "CONCORDIA_CLOUD_OBSERVATION_HOST", null,
    "観測の受け口 URL を指定しないとき、 tailscale と書くとこの PC の Tailscale アドレスを使う。"),
  envInteger("runtime.artifact_port", "runtime", "成果物受け口のポート", "CONCORDIA_ARTIFACT_PORT", null,
    "クラウド実行の成果物を受け取る受け口のポート。 観測を有効にするときは必須。"),
  envString("runtime.artifact_root", "runtime", "成果物の保存先", "CONCORDIA_ARTIFACT_ROOT", null,
    "クラウド実行から受け取った成果物を置くディレクトリ。 観測を有効にするときは必須。"),
  envInteger("runtime.cloud_kick_interval_sec", "runtime", "クラウド実行の自動キック間隔 (秒)", "CONCORDIA_CLOUD_KICK_INTERVAL_SEC", 180,
    "クラウド実行のバッチを定期的に進める間隔。 60 秒未満は 60 秒に切り上げる。 クラウド実行の設定ファイルが無いときは動かない。"),
  // 外部エージェント (Muse) 向けの指令ブリッジ (spec/feature/agent-instructions-bridge.md)。 起動時に読む。
  envString("runtime.instructions_public_host", "runtime", "指令ブリッジの公開ホスト", "CONCORDIA_INSTRUCTIONS_PUBLIC_HOST", null,
    "/v1/instructions を Cloudflare Tunnel で公開するホスト名。 この Host 宛てとトンネル経由の要求は専用の鍵 (下の項目) を必須にし、 登録と状態確認は拒否する。"),
  // 公開経由の Muse 用の口 (poll / ack / result) 専用の鍵 (spec/feature/agent-instructions-bridge.md — 公開経由の鍵)。
  // このパスは Cloudflare Access を Bypass にしてあり、 認証はこの鍵 1 本だけ (Muse と dots で共用)。
  // AI プレイテスト受け口の鍵 (playtest_notify.intake_token) とは分ける。
  {
    key: "agent_instructions.intake_token",
    section: "runtime",
    label: "指令ブリッジの公開経由の鍵",
    description:
      "公開経由 (cc-playtest.ai-run-do.com) の GET /v1/instructions・POST /v1/instructions/:id/ack・/result に求める鍵。"
      + " x-excubitor-token があればそれと、 無ければ Authorization の値と比べる。 このパスは Cloudflare Access を Bypass にしてあり、"
      + " 認証はこの鍵だけ。 Muse と dots で共用の 1 本で、 値は空白なし 32 文字以上なら形は問わない"
      + " (サービストークンの JSON 1 行である必要はない)。"
      + " ローテーション時は Cc・Muse・dots・Ingenium を同時に直す。"
      + " 一致しない・無い要求は本文を読まずに 401。 未設定のあいだは公開経由を全部 401 で断る (loopback は鍵なしで使える)。"
      + " schema_meta に secret-box で暗号化して保存され、 API には実値を返さない。 漏れたらここで差し替えると古い鍵は即無効になる。",
    kind: "secret",
    envName: null,
    dbKey: "agent_instructions.intake_token",
    dbStore: "meta",
    defaultValue: null,
    editable: true,
    stringPattern: "^\\S{32,}$",
    stringPatternDescription: "空白を含まない 32 文字以上",
  },
  {
    key: "agent_instructions.intake_token.dots",
    section: "runtime",
    label: "指令ブリッジの宛先別鍵 (dots)",
    description:
      "公開経由の指令ブリッジで dots 宛て・dots 出し手の要求だけに使える鍵 (CC-INST-INV-13)。"
      + " この鍵で入った要求が他の agent を名乗ると 403。共用鍵と違い、漏れても影響は dots だけに閉じる。"
      + " 空白なし 32 文字以上。schema_meta に secret-box で暗号化して保存され、API には実値を返さない。",
    kind: "secret",
    envName: null,
    dbKey: "agent_instructions.intake_token.dots",
    dbStore: "meta",
    defaultValue: null,
    editable: true,
    stringPattern: "^\\S{32,}$",
    stringPatternDescription: "空白を含まない 32 文字以上",
  },
  {
    key: "agent_instructions.intake_token.duet",
    section: "runtime",
    label: "指令ブリッジの宛先別鍵 (duet)",
    description:
      "公開経由の指令ブリッジで duet 宛て・duet 出し手の要求だけに使える鍵 (CC-INST-INV-13)。"
      + " この鍵で入った要求が他の agent を名乗ると 403。共用鍵と違い、漏れても影響は duet だけに閉じる。"
      + " 空白なし 32 文字以上。schema_meta に secret-box で暗号化して保存され、API には実値を返さない。",
    kind: "secret",
    envName: null,
    dbKey: "agent_instructions.intake_token.duet",
    dbStore: "meta",
    defaultValue: null,
    editable: true,
    stringPattern: "^\\S{32,}$",
    stringPatternDescription: "空白を含まない 32 文字以上",
  },
  {
    key: "agent_instructions.intake_token.muse",
    section: "runtime",
    label: "指令ブリッジの宛先別鍵 (muse)",
    description:
      "公開経由の指令ブリッジで muse 宛て・muse 出し手の要求だけに使える鍵 (CC-INST-INV-13)。"
      + " この鍵で入った要求が他の agent を名乗ると 403。共用鍵と違い、漏れても影響は muse だけに閉じる。"
      + " 空白なし 32 文字以上。schema_meta に secret-box で暗号化して保存され、API には実値を返さない。",
    kind: "secret",
    envName: null,
    dbKey: "agent_instructions.intake_token.muse",
    dbStore: "meta",
    defaultValue: null,
    editable: true,
    stringPattern: "^\\S{32,}$",
    stringPatternDescription: "空白を含まない 32 文字以上",
  },
  {
    key: "agent_instructions.intake_token.grok",
    section: "runtime",
    label: "指令ブリッジの宛先別鍵 (grok)",
    description:
      "公開経由の指令ブリッジで grok 宛て・grok 出し手の要求だけに使える鍵 (CC-INST-INV-13)。"
      + " この鍵で入った要求が他の agent を名乗ると 403。共用鍵と違い、漏れても影響は grok だけに閉じる。"
      + " 空白なし 32 文字以上。schema_meta に secret-box で暗号化して保存され、API には実値を返さない。",
    kind: "secret",
    envName: null,
    dbKey: "agent_instructions.intake_token.grok",
    dbStore: "meta",
    defaultValue: null,
    editable: true,
    stringPattern: "^\\S{32,}$",
    stringPatternDescription: "空白を含まない 32 文字以上",
  },
  {
    key: "agent_instructions.intake_token.gemini",
    section: "runtime",
    label: "指令ブリッジの宛先別鍵 (gemini)",
    description:
      "公開経由の指令ブリッジで gemini 宛て・gemini 出し手の要求だけに使える鍵 (CC-INST-INV-13)。"
      + " この鍵で入った要求が他の agent を名乗ると 403。共用鍵と違い、漏れても影響は gemini だけに閉じる。"
      + " 空白なし 32 文字以上。schema_meta に secret-box で暗号化して保存され、API には実値を返さない。",
    kind: "secret",
    envName: null,
    dbKey: "agent_instructions.intake_token.gemini",
    dbStore: "meta",
    defaultValue: null,
    editable: true,
    stringPattern: "^\\S{32,}$",
    stringPatternDescription: "空白を含まない 32 文字以上",
  },
  {
    key: "agent_instructions.require_bound_token",
    section: "runtime",
    label: "指令ブリッジで宛先別鍵を必須にする",
    description:
      "ON にすると公開経由の指令ブリッジは宛先別鍵だけを受け、共用鍵 (agent_instructions.intake_token) を拒否する (CC-INST-INV-13)。"
      + " 全宛先へ宛先別鍵を配り終えてから ON にすること。OFF (既定) は移行期で、共用鍵も従来どおり通る。",
    kind: "boolean",
    envName: null,
    dbKey: "agent_instructions.require_bound_token",
    dbStore: "meta",
    defaultValue: false,
    editable: true,
  },
  // Conflux (Cf) へのビルド・統合の通知 (spec/feature/conflux-integration.md)。 起動時に読む。
  envString("runtime.conflux_url", "runtime", "Conflux のベース URL", "CONFLUX_URL", null,
    "ビルド・統合の通知を送る Conflux のベース URL。 loopback の HTTP か HTTPS だけ。 URL か鍵 (下の項目) が未設定なら配送は止まる。"),
  {
    key: "runtime.conflux_hook_token",
    section: "runtime",
    label: "Conflux への通知の鍵",
    description: "Conflux の /api/hooks/build-events・/api/hooks/integration に Authorization: Bearer で付ける共有鍵 (Conflux 側と同じ値)。 API には実値を返さない。",
    kind: "secret",
    envName: "CONFLUX_HOOK_TOKEN",
    dbKey: null,
    defaultValue: null,
    editable: false,
  },
  {
    key: "runtime.orbis_vinculum_token",
    section: "runtime",
    label: "Orbis Vinculum のトークン",
    description: "セッションから人間指定のページを操作するとき、Orbis の Vinculum へ接続する認証トークン。 API には実値を返さない。",
    kind: "secret",
    envName: "ORBIS_VINCULUM_TOKEN",
    dbKey: null,
    defaultValue: null,
    editable: false,
  },
] as const;
