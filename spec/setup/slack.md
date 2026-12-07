---
type: setup
title: "Slack bot を動かすための設定 (Hub + session channel)"
description: "Concordia の Hub と公開 Bot-only session channel、Sessions Canvas、終了後 archive を Slack Socket Mode で運用するセットアップガイド。"
service: concordia
domain: chat-platforms
tags:
  - slack
  - websocket
  - webhook
  - typescript
  - auth
  - delegation
  - spawn
  - lifecycle
status: implemented
related:
  - ../feature/slack-platform.md
  - ../feature/reaction-workflow.md
updated: 2026-07-16
---


# Slack bot を動かすための設定 (slack)

## 目的

Concordia のセッション出力を公開 Bot-only session channel に流し、top-level 投稿で inject、ボタンで質問回答、
slash でセッション操作する。bot は Concordia backend と **同一プロセス内**で動く
(`startBackend()` → `startSlackBotManaged()`)。設計詳細は
[`spec/feature/slack-platform.md`](../feature/slack-platform.md)。

bot は **opt-in**。`CONCORDIA_SLACK_ENABLED=1` でない限り完全 no-op で、本体や Discord
連携には一切影響しない (`src/slack/bot.ts`)。Discord と **同時起動可**(両者は独立に
eventBus を購読する)。

接続は **Socket Mode**(outbound WebSocket)。Concordia は loopback 専用で公開 inbound
URL を持てないため、Events API(Request URL 方式)ではなく Socket Mode を使う。

## 設定キー

| キー | 必須 | 意味 |
|------|------|------|
| `CONCORDIA_SLACK_ENABLED` | ◯ (`1`) | これが `1` のときだけ bot 起動。 |
| `CONCORDIA_SLACK_BOT_TOKEN` | ◯ | Bot User OAuth Token (`xoxb-…`)。Web API 呼び出し用。 |
| `CONCORDIA_SLACK_APP_TOKEN` | ◯ | App-Level Token (`xapp-…`)。Socket Mode 接続用。 |
| `CONCORDIA_SLACK_CHANNEL_ID` | ◯ | Hub channel ID (`C…`)。consultation / slash / Cost・Sessions Canvas の配置先。 |
| `CONCORDIA_SLACK_WORKING_IDLE_SEC` | × | 「作業中」表示を消す無進捗秒数 (既定 60、最小 15)。 |
| `CONCORDIA_SLACK_ARCHIVE_DELAY_MIN` | × | session 終了から archive までの分数 (既定 30、`0` は即時)。非負の有限数のみ。 |

4 つの必須キーが揃わないと起動 skip (warn)(`slackEnvReady()` / `src/slack/types.ts`)。

> env は **初期 bootstrap / フォールバック** として使えるが、 **推奨はサービス内設定**(下記)。
> DB に設定された値が env より優先される。

## サービス内設定 (Web UI / API) — env を編集せず設定する

Web UI の **Slack** タブ、 または `/v1/admin/slack` API から token / channel / enabled を
設定できる。**保存した時点で bot を hot 再接続**するのでサービス再起動は不要。

- token (bot/app) は **secret-box で暗号化して DB に保存**(`slack_config` テーブル)。
  平文では持たず、 GET でも値は返さない (set 済みかだけ)。暗号鍵は DB の外に置く:
  env `CONCORDIA_SECRET_KEY`(任意の passphrase)→ 無ければ起動時に
  `concordia.secret.key`(cwd、 gitignore 済)を自動生成。
- DB 値が env より優先。 DB 側を空文字でクリアすると env にフォールバックする。

API:

| Method | Path | 用途 |
|--------|------|------|
| GET | `/v1/admin/slack/config` | redact 済み状態(`bot_token_set` 等、 値は返さない) |
| PUT | `/v1/admin/slack/config` | 設定更新 + hot 再接続。body: `{ enabled?, channel_id?, bot_token?, app_token? }`(空文字=クリア) |
| POST | `/v1/admin/slack/start` `/stop` `/restart` | bot ライフサイクル制御 |

```bash
# 例: token と channel を一括設定して即接続
curl -s -X PUT http://127.0.0.1:11111/v1/admin/slack/config \
  -H "content-type: application/json" \
  -d '{"enabled":true,"channel_id":"C0XXXXXXX","bot_token":"xoxb-...","app_token":"xapp-..."}'
```

実装: `src/api/slack-admin.ts` / `src/slack/config.ts` / `src/shared/secret-box.ts`。

## Slack App 側の設定 (api.slack.com/apps)

1. **Create New App → From scratch**(名前 + ワークスペース選択)。
2. **OAuth & Permissions → Bot Token Scopes** に付与:
   - `chat:write` — 出力投稿 / 作業中 / 質問・ボタン除去・削除 / ライブカード更新 (`chat.postMessage/update/delete`)
   - `channels:manage` — public session channel の作成・archive・topic/purpose 更新・起動者の招待
   - `channels:read` — Hub / mapped public channel の参照と name collision recovery
   - `channels:history` — 公開チャンネルの top-level 発言受信
   - `reactions:read` — リアクション受信(👍=実装着手 等のリアクション制御)
   - `canvases:write` — Cost / `Cc Sessions` Canvas の作成・更新
   - `commands` — `/concordia` slash コマンド
3. **Socket Mode → Enable**。**Basic Information → App-Level Tokens** で
   `connections:write` スコープのトークンを発行 → `xapp-…`(= `CONCORDIA_SLACK_APP_TOKEN`)。
4. **Event Subscriptions → Enable** → **Subscribe to bot events** に `message.channels`
   と `reaction_added` を追加。Socket Mode なので Request URL は不要。
5. **Interactivity & Shortcuts → Enable**(質問ボタン用)。Request URL は不要。
6. **Slash Commands → Create New Command** で `/concordia` を 1 個登録(Request URL 不要)。
   これ 1 個で `stat / prs / spawn / end / help` のサブコマンドを捌く。
7. **Install App** → ワークスペースにインストール → **Bot User OAuth Token `xoxb-…`**
   (= `CONCORDIA_SLACK_BOT_TOKEN`)。

### App manifest で一括作成 (上記 2/4/5/6 を一発で)

**Create New App → From an app manifest** に以下を貼ると、 scopes / slash command /
event subscription / interactivity / Socket Mode をまとめて構成できる(YAML)。

```yaml
display_information:
  name: Concordia
  description: Multi-agent session coordinator bridge
features:
  bot_user:
    display_name: Concordia
    always_online: true
  slash_commands:
    - command: /concordia
      description: Concordia session control
      usage_hint: stat | prs | spawn | end | help
      should_escape: false
    - command: /co-spawn
      description: 新規セッションを起動 (引数なしでフォーム)
      usage_hint: "[claude|codex] [cwd]"
      should_escape: false
    - command: /co-stat
      description: 全セッションの現況
      should_escape: false
    - command: /co-prs
      description: PR キュー
      should_escape: false
    - command: /co-end
      description: セッション終了
      usage_hint: "<session_id 先頭8桁>"
      should_escape: false
    - command: /co-rename
      description: セッションのやる事を変更
      usage_hint: "<session_id 先頭8桁> <新タイトル>"
      should_escape: false
    - command: /co-help
      description: Concordia slash のヘルプ
      should_escape: false
oauth_config:
  scopes:
    bot:
      - chat:write
      - channels:manage      # public session channel の作成・archive
      - channels:history
      - channels:read
      - reactions:read        # 👍=実装着手 等のリアクション制御
      - canvases:write        # 「コスト」Canvas の作成・更新
      - commands
settings:
  event_subscriptions:
    bot_events:
      - message.channels      # Hub + public session channel の top-level ingress
      - reaction_added        # リアクション制御の入口
  interactivity:
    is_enabled: true
  socket_mode_enabled: true
  org_deploy_enabled: false
  token_rotation_enabled: false
```

manifest で**作れないもの**は手動で残す:
- **App-Level Token** (`xapp-…`, scope `connections:write`) を Basic Information → App-Level Tokens で発行(手順 3)。
- **Install App** で `xoxb-…` を取得(手順 7)。
- bot を Hub channel に `/invite`。session channel は Bot が作成者として自動参加する。

## `/co-spawn` で委託テンプレ起動 (slash → モーダル)

**`/co-spawn`**(引数なし)で **アクティブな delegation テンプレ一覧**をモーダルに出し、
選ぶ → そのテンプレの入力欄が現れる → 「起動」で委託セッションを spawn する。
`/concordia spawn <provider> [cwd]` で毎回 provider を打つ代わりの GUI 経路。

仕組み(単一モーダル + 起動ボタン常設):
1. `/co-spawn` → `/v1/delegation/templates`(active のみ)+ ワークスペースルート直下の
   ディレクトリ一覧を取得 → `views.open`。モーダルは **テンプレ select（dispatch_action 付き
   の必須 input）+ 作業ディレクトリ select + 初回注入プロンプト（任意・複数行）+「起動」**。
   起動ボタンは最初から在る(テンプレ select が `dispatch_action` 付き input なので submit を
   持てる)。
2. テンプレを選ぶと `block_actions` が届き、`views.update` で **そのテンプレの `input_schema`
   入力欄**を追加(`target_repo` は作業ディレクトリ選択が兼ねるので描画しない)。
3. 送信(`view_submission`)を **既存の Socket Mode 接続**で受け、`/v1/admin/spawn-session` のテンプレ起動に
   `{template, inject_prompt:true, cwd, args(target_repo=作業ディレクトリ), prompt=初回プロンプト, requester_slack_user_id}` で流す。
   Concordia は押した人を持ち主の判定で引き直し、持ち主のときだけ個人契約で起動する (委託の HTTP API は AI セッションも
   呼ぶので個人契約では起動しない。[個人契約での自動起動の停止](../feature/personal-contract-auto-stop.md))。
   結果(`✅ 委託起動: <call_name> pid=…`)は運用チャンネルに通知。

spawn / delegation と `/concordia end` は Socket Mode payload の Slack user ID を社員名簿
(`staff_members`, platform=`slack`) の役職と照合する (いずれも管理職以上)。ID 欠落・未登録・
役職不足・判定関数の未注入は API 呼び出し前に拒否する
([staff-roster.md](../feature/staff-roster.md))。
Workflow Builder の `function_executed` が actor ID を含まない構成では、workflow input の
`user_id` を明示しなければ fail closed で起動しない。

- **作業ディレクトリ**はワークスペースルート(`adminState.getWorkspaceRoots()`)直下の
  ディレクトリから選ぶ。cwd と、テンプレが要求する `target_repo` 引数を兼ねる。
- **初回注入プロンプト**は `extra_prompt` として render 後の初期プロンプト末尾に
  「## 追加の初回指示（人間）」として追記される(テンプレ render とは別経路、全テンプレ共通)。

実装は `src/slack/delegation-modal.ts`(view 組み立て/選択・送信パース、純粋)+
`src/slack/slash.ts`(`listDelegationTemplates` / `invokeDelegation`)+ `src/slack/bot.ts` の
`slash_commands` / `interactive`(`block_actions` の views.update と `view_submission`)+
`src/api/register-core.ts`(テンプレ起動と初回プロンプトの追記)。

> アクティブなテンプレが無い場合は ephemeral で案内。`/co-spawn claude [cwd]`(引数あり)は
> 従来どおり **素のセッション**を即 spawn するフォールバックとして残る。

> **Enterprise Grid も Workflow Builder も不要**。公開 URL も不要(loopback 設計のまま)。
> 無料プランでも動く(モーダルは標準機能)。

### 1. `/co-spawn` slash コマンドを登録

上の **app manifest** に `/co-spawn` を入れてある。既存アプリに後付けするなら api.slack.com/apps →
該当アプリ → **Slash Commands → Create New Command** で `/co-spawn` を 1 個追加(Request URL
不要)。**Interactivity** が Enable であること(質問ボタンと共用、既定で有効)。

追加後、 **Install App**(再インストール)で反映。コードは同梱済みなので env / 追加設定は不要、
bot を再接続(Slack タブ保存 / `/restart` / プロセス再起動)すれば有効。

### 2. 使い方

- **`/co-spawn`**(引数なし)→ フォームが開く。provider(claude / codex)を選び、 作業ディレクトリ
  (任意)を入れて「起動」。spawn 結果(pid 等)が運用チャンネルに出る。
- **`/co-spawn claude E:\Document\Ars\Cernere`** のように引数を付ければフォームを出さず即起動。
- 従来の **`/concordia spawn …`** もそのまま使える。

### トラブルシュート

- **`/co-spawn` が出てこない**: Slash Command 登録後に **再インストール**したか。
- **フォームが開かない**: **Interactivity** が Enable か。bot を再接続したか。
- **「provider は claude / codex のいずれか」**: 引数起動で provider 名が不正。`claude` / `codex` を。

### (任意) Workflow Builder のカスタムステップにもしたい場合

コードには custom function `spawn_session` のハンドラ(`socket.on("function_executed", …)`)も
同梱しており、 Workflow Builder のステップとして spawn を呼ぶことも**理屈上は**できる。ただし
カスタムステップは **Enterprise Grid でアプリを Org レベルに有効化**(org-ready + org インストール、
**Org 管理者の操作**)+ `function_executed` bot event 購読が必須で、 custom function を含む
ワークフローは**実行回数の従量課金**が乗る。手間と制約が大きいので、 通常は上記 `/co-spawn` で十分。
Grid 環境で本当に Workflow Builder ステップにしたい時だけ、 Org 管理者に Org レベル有効化を依頼し、
Functions GUI で `spawn_session`(input: provider/cwd、 output: result)を作る。

## Hub channel の用意

- Hub channel を 1 つ作る(例 `#concordia`)。
- **bot をチャンネルに招待**(`/invite @<botname>`)。招待しないと発言の受信も投稿もできない。
- チャンネル ID (`C…`) を取得(チャンネル名クリック → 最下部、またはリンク末尾)。
- session channel は `cc-run-<short-id>-<slug>` で Bot が public channel として作る。人間は自動 invite しない。

## `.env`(`E:\Document\Ars\Concordia\.env`)

```
CONCORDIA_SLACK_ENABLED=1
CONCORDIA_SLACK_BOT_TOKEN=xoxb-...
CONCORDIA_SLACK_APP_TOKEN=xapp-...
CONCORDIA_SLACK_CHANNEL_ID=C0XXXXXXX
# 任意
CONCORDIA_SLACK_WORKING_IDLE_SEC=60
CONCORDIA_SLACK_ARCHIVE_DELAY_MIN=30
```

`.env` は `tsx --env-file-if-exists=.env` 経由で読まれる(Discord と同じ)。

## 検証

Concordia 再起動後、ログに次が出れば接続成功:

```
Slack platform connected (channel=C…, bot=U…)
```

`CONCORDIA_SLACK_ENABLED` が無ければ `CONCORDIA_SLACK_ENABLED != 1; skip` で no-op。

## 使い方

- **セッション出力**: session ごとの public channel が立ち、AI 応答は top-level に流れる。
  作業中は channel top-level に「🔄 作業中…」(進捗で消えて落ち着くと再掲、idle で除去)。
- **channel header = ライブカード**: 最初の message は「使用 AI / 現在の作業内容」を表示し続け、
  作業が進むと更新される。セッション終了で `✅ Done` + サマリーポエムに差し替わる。
- **指示を送る**: mapped session channel に **top-level 投稿** → inject。thread reply は routing せず ignore。
- **Sessions Canvas**: Hub の `Cc Sessions` から active / waiting / completed / failed channel を辿る。
- **終了後**: `CONCORDIA_SLACK_ARCHIVE_DELAY_MIN` の猶予後に channel を archive。失敗時は次回 sweep で再試行。
- **👍 リアクションで指示**(`CONCORDIA_REACTION_WORKFLOW=1` の時): Concordia の投稿に
  リアクションを付けると処理が走る。👍/🆗=提案をそのまま実装着手、📝/✅=タスク登録、
  👀=メモ、😄/😡=作業メモリ記録。詳細は [`spec/feature/reaction-workflow.md`](../feature/reaction-workflow.md)。
- **Hub の top-level 発言** → `consultation` メタチャットへ。
- **質問 (AskUserQuestion)**: session channel top-level にボタンが出る → 押して回答。ローカル(端末)で
  答えた場合はボタンが自動失効(再クリックは弾かれる)。
- **slash**:
  - `/co-spawn` — 新規セッション起動(引数なしで provider/cwd フォーム、引数で即起動)
  - `/co-stat` — 全セッション現況
  - `/co-prs` — PR キュー
  - `/co-end <session_id 先頭8桁>` — セッション終了
  - `/co-rename <session_id 先頭8桁> <新タイトル>` — やる事を変更
  - `/co-help` — ヘルプ
  - 従来の `/concordia <sub>`(stat / prs / spawn / end / rename / help)も同じ動作で使える。
    `/co-<sub>` は同じサブコマンドを独立 slash に分解しただけ(`src/slack/bot.ts` で dispatch)。

## トラブルシュート

- **`… skip` で起動しない**: 4 つの必須キーのいずれか欠落。`CONCORDIA_SLACK_*` を確認。
- **発言が inject されない / 出力が出ない**: bot を Hub に**招待**したか、`channels:history`
  と `message.channels` イベントが有効か、`CONCORDIA_SLACK_CHANNEL_ID` が Hub と
  一致しているか。
- **session channel が作られない**: `channels:manage` を付与して app を再インストールしたか。
  ログの `missing_scope` / `restricted_action` を確認。thread 方式への fallback は行わない。
- **質問ボタンが効かない**: **Interactivity** が Enable か。
- **`/concordia` が出てこない**: Slash Command を登録後、アプリを**再インストール**したか。
- **`auth.test failed`**: `CONCORDIA_SLACK_BOT_TOKEN`(`xoxb-`)が不正。

## 非対象

- private session channel / 人間の自動 invite / sidebar section 自動管理。
- cost / monitor / pr-queue / status-card ダッシュボードの全移植(`stat`/`prs` slash で代替)。
- slash `skill`(Lictor sidecar の port proxy が要るため。Discord も同様)。

詳細・根拠は [`spec/feature/slack-platform.md`](../feature/slack-platform.md)。
