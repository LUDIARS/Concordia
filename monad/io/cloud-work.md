# クラウドへの委託 (`cloud-work`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

セッションから、クラウドの環境へ作業を出します。C++ 版の Cc は作業のセッションを持たないので、ここは動きません。登録したワークフローの仕事は「頼んだ仕事」で見られます。

開く所: `/ui#cloud-work`。Cc の画面でだけ開ける

受け取る値 (`#cloud-work?名前=値`): `session`

必須パーツ:

- `cloud-run-start`: 手元では重い作業を、クラウドへ頼みます。
- `cloud-run-list`: 届いたか分からない依頼を、送り直さずに確かめます。

## 読む

### `sessions.list`

動いている・途絶えた・終わった走行。段は `read`。使うパーツ: `cloud-session`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `active` | 並び | 必ず |
| `active[].id` | 文字 | 必ず |
| `active[].metadata.project` | 文字 | 無い時がある |
| `active[].provider` | 文字 | 必ず |
| `active[].repo_path` | 文字 | 必ず |

断り:

- `nexus_unavailable`: この Cc は、拠点の Nexus からの報告を受けていません。

### `cloud.targets`

その作業から使えるクラウドの環境。段は `read`。使うパーツ: `cloud-run-start`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `GET /v1/delegation/cloud/targets`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `targets` | 並び | 必ず |
| `targets[].id` | 文字 | 必ず |
| `targets[].label` | 文字 | 必ず |
| `targets[].provider` | 文字 | 必ず |
| `targets[].ready` | 真偽 | 必ず |
| `targets[].transferMode` | `git` `s3` `drive` | 必ず |

断り:

- `cloud_active_session_required`: 動いているセッションからだけ頼めます。

### `cloud.runs`

その作業からクラウドへ出した仕事。段は `read`。使うパーツ: `cloud-run-list`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `GET /v1/delegation/cloud/runs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs[].attemptId` | 文字 | 必ず |
| `runs[].receipt.remoteId` | 文字 | 無い時がある |
| `runs[].reconciliation` | 組 (空あり) | 必ず |
| `runs[].reconciliation.remoteId` | 文字 | 無い時がある |
| `runs[].state` | 文字 | 必ず |
| `runs[].targetId` | 文字 | 必ず |
| `runs[].verified` | 組 (空あり) | 必ず |
| `runs[].verified.artifacts` | 並び | 無い時がある |
| `runs[].verified.artifacts[].name` | 文字 | 無い時がある |

1 件も無い時: 「まだありません。」

断り:

- `cloud_active_session_required`: 動いているセッションからだけ頼めます。

### `cloud-batches.list`

まとめて出した仕事の一覧。段は `read`。使うパーツ: `cloud-batch-list`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `GET /v1/delegation/cloud/batches`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `batches[].batchId` | 文字 | 必ず |
| `batches[].counts[].count` | 整数 | 必ず |
| `batches[].counts[].phase` | `queued` `unknown` `running` `remote_ready` `remote_error` `collected` | 必ず |
| `batches[].finished` | 真偽 | 必ず |
| `batches[].lastError` | 文字 (空あり) | 必ず |
| `batches[].shards[].attemptId` | 文字 | 必ず |
| `batches[].shards[].phase` | `queued` `unknown` `running` `remote_ready` `remote_error` `collected` | 必ず |
| `batches[].shards[].remoteId` | 文字 (空あり) | 必ず |
| `batches[].stopped` | 真偽 | 必ず |
| `batches[].targetId` | 文字 | 必ず |

1 件も無い時: 「ありません。」、「まだ 1 件も出していません。」

断り:

- `cloud_batch_unavailable`: まとめて出す機能を使っていません。
- `cloud_active_session_required`: 動いているセッションからだけ頼めます。
- `invalid_cloud_request`: 頼む中身の形が違います。

Node 版は counts を組で返す。名前の決まらない組は画面で並べられないので、組ではなく 1 件ずつの並びで返す。

## 行う

### `cloud.start`

クラウドへ仕事を出す。段は `human`。行う前に確かめる。使うパーツ: `cloud-run-start`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/runs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `targetId` | 文字、100 文字まで | 必須 | 入力欄「送り先」 |
| `taskReference` | 文字、200 文字まで | 必須 | 入力欄「Actio のタスク」 |
| `instruction` | 文字、12000 文字まで | 必須 | 入力欄「作ってほしい物」 |
| `computeReason` | 文字、1000 文字まで | 必須 | 入力欄「計算が重いわけ」 |
| `llmReason` | 文字、1000 文字まで | 必須 | 入力欄「AI の判断が要るわけ」 |
| `gpuRequired` | 真偽 | 任意 | 入力欄「GPU が必ず要る」 |
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `attemptId` | 文字 | 必ず |

断り:

- `cloud_active_session_required`: 動いているセッションからだけ頼めます。
- `invalid_cloud_request`: 頼む中身の形が違います。

Node 版は依頼の番号 (attemptId) を画面が作って送る。宣言の画面は番号を作れないので、口が決めて返す。送り直しは、画面の口の requestId で 1 度だけにする。

### `cloud.collect`

成果物を回収する。段は `human`。使うパーツ: `cloud-run-list`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/runs/:id/collect`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `id` | 文字、100 文字まで | 必須 | `{attemptId}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cloud_active_session_required`: 動いているセッションからだけ頼めます。
- `invalid_cloud_request`: 頼む中身の形が違います。

### `cloud.reconcile`

届いたか分からない依頼を、提供元の作業と照らす。送り直しはしない。段は `human`。行う前に確かめる。使うパーツ: `cloud-run-list`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/runs/:id/reconcile`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `id` | 文字、100 文字まで | 必須 | `{attemptId}` |
| `remoteId` | 文字、206 文字まで | 任意 | 入力欄「提供元で確かめた作業の番号」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cloud_active_session_required`: 動いているセッションからだけ頼めます。
- `invalid_cloud_request`: 頼む中身の形が違います。

### `cloud-batches.stop`

まとめて出した仕事の、残りを出すのを止める。段は `human`。行う前に確かめる。使うパーツ: `cloud-batch-list`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/batches/:id/stop`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `id` | 文字、90 文字まで | 必須 | `{batchId}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cloud_batch_unavailable`: まとめて出す機能を使っていません。
- `cloud_active_session_required`: 動いているセッションからだけ頼めます。
- `invalid_cloud_request`: 頼む中身の形が違います。

## 移る先

`#cloud-aws`、`#cloud-colab`、`#cloud-work`、`/v1/delegation/cloud/runs/{$up.attemptId}/artifacts/{name}?session_id={$props.session}`
