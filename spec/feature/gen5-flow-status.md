---
id: CC-GEN5-STATUS
domain: gen5-flow
status: draft
---

# Gen5 の流れの状態 (8 ステップ・サービス・Actio タスク)

プロジェクトごとに、Gen5 の 8 ステップがどこまで進み、どこで止まっているかを 1 回の GET で返す。
読むのは Calliope (止まりを Slack へ知らせる) と Breviarium (画面表示) を想定する。この API は読むだけで、
どのステップの状態も書き換えず、サービスの起動・停止もしない。

関連: UX-CC-W4 (通知を見れば今必要な判断が分かる)、UX-CC-W5 (外部サービスが中断しても安全に続けられる)、
CC-INV-04 (未確認を成功・完了へ変換しない)。Gen5 の流れ専用の UX 価値 ID は未採番 (draft、LLM 作成)。
ループを Cc 自身が回す側 (段階・周回の記録、振り分け・中継、Actio、再試遊の起動 = 契約 C2) は
[送り手の仕様](gen5-flow-driver.md) (CC-GEN5-DRIVE) に分けた。

既存の `src/desk/gen5-stage.ts` (CC-DESK-GEN5、受付担当が先頭行で報告する 9 工程の表示ラベル) はこの仕様と別物で、
変更しない。置き換えるかどうかは別 PR で決める。

## 用語

| 用語 | 意味 | 混同しないもの |
|---|---|---|
| ステップ | Gen5 の 8 段階のひとつ (下表)。Cc のコードの表で定義する | 受付担当の 9 工程ラベル (CC-DESK-GEN5) |
| シグナル | ステップが動いた証拠になる記録。`source:kind` で表す | ステップの完了 |
| 最後のシグナル | そのステップのシグナルのうち Cc が最後に保存したもの | 送信元での最新の出来事 |
| 止まり (stalled) | 流れの先頭のステップで、既定の時間シグナルが無い | サービスの停止、失敗 |

## 8 ステップとシグナル (CC-GEN5-STATUS-01)

表の正本は `src/gen5-flow/domain/steps.ts`。シグナルの kind は 2026-12-13 に各送信元のコードと
Cc の保存値で確かめた (下の「確かめた事実」)。

| id | 名前 | 担い手 | シグナル | 止まりとみなす時間 (分) |
|---|---|---|---|---|
| 1 | 自動で遊ぶ | Ingenium | `ig:playtest-review`、`vo:ai-playtest-review` | 1440 |
| 2 | 感想 | Ingenium（Voluptas の一時代行） | `ig:feedback-stacked`、`vo:playtest-judgment`、`cf:comment`、`cf:reply`、`cf:ai-summary`、`cf:rating` | 1440 |
| 3 | 議論 | Discutere | `di:discussion-concluded`、`di:improvement_proposal` | 1440 |
| 4 | 改善の提案 | AI | `di:improvement_proposal`、`cc:gen5-proposal`、`cc:gen5-triage` | 720 |
| 5 | 試作の流れ管理 | Conflux | `cc:gen5-relayed`、`cf:tide-closed`、`cf:build`、`cf:playtest`、`cf:adoption` | 1440 |
| 6 | スプリント自走 | Actio | `cc:gen5-actio-task`、`terpsichore:sprint-decision` | 2880 |
| 7 | 実装・審査・取り込み | Cc セッション → Anatomia・Augur → Revisor | `cc:gen5-implement-started`、`cc:gen5-review-started`、`cc:gen5-review-verdict` | 1440 |
| 8 | 再試遊 | Revisor マージ → Ingenium | `merge-return:observed`、`merge-return:queued`、`cc:gen5-replay-started` | 1440 |

この表は #248 の版から変えた ([送り手の仕様](gen5-flow-driver.md) の「#248 からの差分」)。`cc:gen5-stage` と `cc:gen5-cycle` は
どのステップのシグナルでもない (段階と周回の記録、CC-GEN5-DRIVE-02)。

- `ig` `vo` `cf` `di` `cc` `terpsichore` のシグナルは変更列 (CC-MGMT-02、`management_events`) から読む。
- `merge-return:*` は変更列ではなく、マージ後の再試遊の受付台帳 (CC-MERGE-RETURN、`merge_playtest_returns`) から読む。
  台帳の記録はどの `status` でも「マージを観測した」証拠、`status = queued` の記録は「再試遊を払い出した」証拠で、
  どちらもマージ後なのでステップ 8 とする (審査中のステップ 7 は `cc:gen5-review-*` で表す)。台帳には受信時刻が無いので、`received_at` は `observed_at` と同じ値、
  `seq` は `null` を返す。
- 1 つのシグナルが 2 つのステップにある (`di:improvement_proposal` は 3 と 4)。どちらのステップの最後のシグナルにもなる。
- 止まりとみなす時間は初期値。運用で見直す。

## 状態の判定 (CC-GEN5-STATUS-02、純関数 `src/gen5-flow/domain/status.ts`)

- `current_step`: すべてのステップの最後のシグナルのうち、`observed_at` が最も新しいもの (同時刻なら `seq` が大きいもの、
  さらに同じなら後のステップ) のステップ。シグナルが 1 つも無ければ `null`。
- ステップの `state`:
  - `no_signal`: 一度もシグナルが来ていない。
  - `active`: 最後のシグナルの `observed_at` から `stalled_after_minutes` 経っていない。
  - `stalled`: `current_step` のステップで、`stalled_after_minutes` 以上経った (流れの先頭で次が来ていない)。
  - `idle`: `current_step` ではないステップで、`stalled_after_minutes` 以上経った (流れが先へ進んだか、休んでいる)。
  - `unknown`: 変更列か受付台帳を読めなかった (`signals_error` に理由)。空の成功にしない。
- 時刻の差は呼んだ時点の `generated_at` と比べる。送信元の時計が進んでいて `observed_at` が未来でも `active` とする。

## プロジェクトコードの照合 (CC-GEN5-STATUS-03)

- `:code` は Cc の登録プロジェクトコード。完全一致が無いときは、コードかプロジェクト名が大小を無視して一致する登録が
  ちょうど 1 件ならそのコードに寄せる (`resolvePlaytestProjectCode` と同じ規則)。どれにも決まらなければ
  404 `project_not_registered`。応答の `project_code` は寄せた後の登録コード。
- 変更列には送信元が別の綴りで送った行がある (例: Ingenium の gameId `ice` で保存された 6 件。登録コードは `ICE`)。
  変更列に保存されている各 `project_code` を同じ規則で登録コードへ寄せ、このプロジェクトに寄るものも読む。

## サービス (CC-GEN5-STATUS-04)

- Excubitor の `GET /api/v1/services` を 1 回読み、下表のサービスだけを返す。表は `src/gen5-flow/domain/steps.ts`。

  | code | ステップ |
  |---|---|
  | `ingenium` | 1, 2, 8 |
  | `concordia` | 4, 7, 8 |
  | `discutere` | 3 |
  | `conflux` | 5 |
  | `actio` | 6 |
  | `anatomia` `augur` `revisor` | 7 |

- `state` は Excubitor の値を Cc の語に写す: `running` `stopped` `crashed` はそのまま、それ以外は `unknown`、
  catalog に無いサービスは `not_registered`。Voluptas と Terpsichore はこの PC の catalog に無いので表に載せていない。
- Excubitor を読めなければ `items: []`、`error` に理由を入れる。待つ上限は 5 秒。

## Actio タスク (CC-GEN5-STATUS-05)

- Actio の場所と認証は既存の Actio 連携 (`ActioTransport` と `createActioBindingReader`、CONCORDIA_ACTIO_TASK_BINDINGS か
  Actio のプロジェクト登録) を使う。`GET /api/tasks?scope=all&project=<binding の projectId>&status=open,in_progress,blocked`
  (binding に team があれば `team_id` も) を読む。`project` は Cc のコードではなく binding の projectId。
- 終わっていないタスク (`open` `in_progress` `blocked`) だけを返す。1 ページ 500 件、最大 2 ページ (1000 件)。
  それを超えたら `truncated: true`。
- 項目は `id` `title` `status` `executor_type` `sprint_id` `updated_at`。Actio の値をそのまま写し、無ければ `null`。
- binding が無い・複数ある・Actio に届かない・応答の形が違うときは `tasks: []`、`error` に理由を入れる。

## 契約 C1: `GET /v1/gen5/projects/:code/status` (loopback)

```jsonc
{
  "project_code": "ICE",
  "generated_at": 1797000000000,          // Unix ミリ秒
  "current_step": 1,                      // 無ければ null
  "signals_error": null,                  // { code, message } | null
  "cycle": { "number": 3, "started_at": 1796… },   // 最新の cc:gen5-cycle。無い・読めなければ null (CC-GEN5-DRIVE-02)
  "steps": [{
    "id": 1, "name": "自動で遊ぶ", "owner": "Ingenium",
    "signals": ["ig:playtest-review", "vo:ai-playtest-review"],
    "last_event": { "seq": 6, "source": "ig", "kind": "playtest-review", "summary": "…",
                    "observed_at": 1796…, "received_at": 1796… },   // | null
    "state": "idle",                      // idle | active | stalled | no_signal | unknown
    "stalled_after_minutes": 1440
  }],
  "services": { "items": [{ "code": "ingenium", "name": "…", "state": "stopped", "gen5_steps": [1, 2, 8] }], "error": null },
  "actio": { "tasks": [{ "id": "…", "title": "…", "status": "open", "executor_type": "ai", "sprint_id": null,
                         "updated_at": "…" }], "truncated": false, "error": null }
}
```

- 3 つの情報源 (変更列と受付台帳・Excubitor・Actio) は独立に並行して読む。1 つの失敗は他を止めず、
  失敗した源だけ `error` (`{ code, message }`) を入れる。HTTP は 200。
- `error.code`: `signals_unavailable` / `excubitor_unavailable` / `actio_binding_missing` / `actio_binding_ambiguous` /
  `actio_unavailable`。`message` は短い説明で、資格情報・応答本文・スタックを含めない。
- 未登録のコードは 404 `{ error: "project_not_registered" }`。
- 草案 (引継ぎ書) からの変更: `services.items[].gen5_step` を `gen5_steps` (配列) に、`steps[].state` に `unknown` を、
  `signals_error` と `actio.truncated` を足した。`error` は文字列ではなく `{ code, message }`。

## 失敗と復旧

- 読むだけなので、失敗しても状態は変わらない。呼び手は次の呼び出しで取り直す。
- 止まり (`stalled`) の通知は呼び手 (Calliope) の責務。この API は通知しない。
- ロールバックはルートの登録を外すだけで、保存する表は無い。

## 実装の配置

| 責務 | ファイル |
|---|---|
| ステップの表・サービスの表 | `src/gen5-flow/domain/steps.ts` |
| 状態の判定 (純関数) | `src/gen5-flow/domain/status.ts` |
| 手順 (3 つの源を独立に読む) | `src/gen5-flow/application/project-status.ts`、口は `application/ports.ts` |
| 変更列・受付台帳の読み取り | `src/gen5-flow/adapters/signal-source.ts` (所有者のリポジトリの読み取りメソッドを使う) |
| Excubitor | `src/gen5-flow/adapters/excubitor-services.ts` |
| Actio | `src/gen5-flow/adapters/actio-tasks.ts` |
| HTTP | `src/api/gen5-status.ts` |

変更列 (management) と受付台帳 (conflux-integration) には読み取りメソッドを足すだけで、行は書き換えない。

## 確かめた事実 (2026-12-13、MELPOT PC)

- Cc の SQLite の `management_events` は 6 件だけで、すべて `project_code = 'ice'`、`ig:playtest-review`、`origin = ai`
  (最後は 2026-12-01)。`cf` `vo` `di` `cc` `terpsichore` のシグナルは 1 件も保存されていない。
- Conflux (`src/cc-management-feed/domain/model.ts`) の kind は `comment` `reply` `ai-summary` `rating` `adoption` `build`
  `playtest`、source は `cf`。引継ぎ書にあった `discussion` `accept` `reject` は無い。
- Di・Terpsichore の kind は CC-MGMT-02 の送信契約 (`di:discussion-concluded`、`terpsichore:sprint-decision`)。
  `di:improvement_proposal`・`vo:*`・`cc:gen5-*` は送信元の実装を確かめていない (引継ぎ書の案のまま)。
- `merge_playtest_returns` は 0 件。有効なプロジェクトは `Ai` だけで、ICE は再試遊の帰還を有効にしていない。
- Excubitor の catalog に `voluptas` と `terpsichore` は無い。`actio` は catalog 上 `stopped`。
- Actio の `GET /api/tasks` の `project` は Actio の projectId で、Cc の既存連携は binding の `projectId` を渡している。
  loopback の local mode でトークン無しに通るかは、Actio が止まっているため確かめていない。
