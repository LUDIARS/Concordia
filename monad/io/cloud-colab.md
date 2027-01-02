# Colab での実行 (`cloud-colab`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

本人がその場で見ながら、Colab で動かします。C++ 版の Cc は作業のセッションを持たないので、ここは動きません。登録したワークフローの仕事は「頼んだ仕事」で見られます。

開く所: `/ui#cloud-colab`。Cc の画面でだけ開ける

受け取る値 (`#cloud-colab?名前=値`): `session`

必須パーツ:

- `colab-targets`: 使える実行先と、使えないわけを見てから始めます。
- `colab-runs`: 資源が空いたかと、成果の良しあしを確かめます。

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

### `cloud-colab.targets`

登録してある Colab の実行先。段は `read`。使うパーツ: `colab-targets`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `GET /v1/delegation/cloud/colab/targets`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `targets[].destination` | 文字 | 必ず |
| `targets[].gpu` | 文字 | 必ず |
| `targets[].id` | 文字 | 必ず |
| `targets[].label` | 文字 | 必ず |
| `targets[].maxSeconds` | 整数 | 必ず |
| `targets[].ready` | 真偽 | 必ず |
| `targets[].reason` | 文字 (空あり) | 無い時がある |

1 件も無い時: 「登録した実行先はありません。」

断り:

- `cloud_colab_owner_required`: 本人だけができます。

### `cloud-colab.runs`

Colab で動かした仕事。段は `read`。使うパーツ: `colab-runs`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `GET /v1/delegation/cloud/colab/runs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs[].artifactVerification` | 組 (空あり) | 必ず |
| `runs[].artifactVerification.checkpoints` | 並び | 無い時がある |
| `runs[].artifactVerification.checkpoints[].name` | 文字 | 無い時がある |
| `runs[].artifactVerification.checkpoints[].sha256` | 文字 | 無い時がある |
| `runs[].artifactVerification.checkpoints[].uri` | 文字 | 無い時がある |
| `runs[].artifactVerification.siteFiles` | 並び | 無い時がある |
| `runs[].artifactVerification.siteFiles[].bytes` | 整数 | 無い時がある |
| `runs[].artifactVerification.siteFiles[].name` | 文字 | 無い時がある |
| `runs[].artifactVerification.siteFiles[].sha256` | 文字 | 無い時がある |
| `runs[].attemptId` | 文字 | 必ず |
| `runs[].canCollectSite` | 真偽 | 無い時がある |
| `runs[].deadlineAt` | 時刻 (ミリ秒) | 必ず |
| `runs[].error` | 文字 (空あり) | 必ず |
| `runs[].providerTerminal` | `unknown` `running` `succeeded` `failed` `cancelled` | 必ず |
| `runs[].qualityAcceptance` | `pending` `accepted` `rejected` | 必ず |
| `runs[].receipt.requestId` | 文字 | 無い時がある |
| `runs[].resourceRelease` | 文字 | 必ず |
| `runs[].siteDeadlineAt` | 時刻 (ミリ秒) (空あり) | 無い時がある |
| `runs[].sitePhase` | 文字 (空あり) | 無い時がある |
| `runs[].stopProgress` | `none` `requested` `confirmed` | 無い時がある |
| `runs[].stopReason` | 文字 (空あり) | 必ず |
| `runs[].targetId` | 文字 | 必ず |
| `runs[].workerReport` | 組 (空あり) | 必ず |
| `runs[].workerReport.exitCode` | 整数 | 無い時がある |
| `runs[].workerReport.metrics` | 並び | 無い時がある |
| `runs[].workerReport.metrics[].name` | 文字 | 無い時がある |
| `runs[].workerReport.metrics[].value` | 数 | 無い時がある |
| `runs[].workerReport.tests` | 組 | 無い時がある |
| `runs[].workerReport.tests.failed` | 整数 | 無い時がある |
| `runs[].workerReport.tests.skipped` | 整数 | 無い時がある |
| `runs[].workerReport.tests.total` | 整数 | 無い時がある |

1 件も無い時: 「まだありません。」

断り:

- `cloud_colab_owner_required`: 本人だけができます。

Node 版は metrics を組で返す。名前の決まらない組は画面で並べられないので、組ではなく 1 件ずつの並びで返す。

## 行う

### `cloud-colab.start`

本人が同席して、Colab で動かす。段は `human`。行う前に確かめる。使うパーツ: `colab-targets`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/colab/runs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `taskReference` | 文字、200 文字まで | 必須 | 入力欄「Actio のタスク」 |
| `seconds` | 整数 | 必須 | 入力欄「動かす長さ (秒)」 |
| `ownerApproved` | 真偽 | 必須 | 入力欄「公開してよいコードと、秘密でないデータだけを、上の送り先で動かす」 |
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `targetId` | 文字、100 文字まで | 必須 | `{id}` |
| `evidence` | 組 | 必須 | `{"code":"public","data":"non_confidential","destination":"{destination}"}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `attemptId` | 文字 | 必ず |

断り:

- `cloud_colab_owner_required`: 本人だけができます。
- `invalid_cloud_request`: 頼む中身の形が違います。
- `cloud_colab_site_not_registered`: 本社の Excubitor に拠点が登録されていません。
- `cloud_colab_site_mesh_not_ready`: 拠点の間の認証の設定を確かめてください。
- `cloud_colab_site_unreachable`: 拠点につながりません。

Node 版は依頼の番号 (attemptId) を画面が作って送る。宣言の画面は番号を作れないので、口が決めて返す。送り直しは、画面の口の requestId で 1 度だけにする。

### `cloud-colab.stop`

Colab の実行を止めるように頼む。段は `human`。行う前に確かめる。使うパーツ: `colab-runs`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/colab/runs/:id/stop`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `id` | 文字、100 文字まで | 必須 | `{attemptId}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cloud_colab_owner_required`: 本人だけができます。
- `invalid_cloud_request`: 頼む中身の形が違います。

### `cloud-colab.collect`

Colab の成果を確かめる。段は `human`。使うパーツ: `colab-runs`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/colab/runs/:id/collect`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `id` | 文字、100 文字まで | 必須 | `{attemptId}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cloud_colab_owner_required`: 本人だけができます。
- `invalid_cloud_request`: 頼む中身の形が違います。

### `cloud-colab.quality`

Colab の成果を、合格か不合格に決める。段は `human`。行う前に確かめる。使うパーツ: `colab-runs`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/colab/runs/:id/quality`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `id` | 文字、100 文字まで | 必須 | `{attemptId}` |
| `quality` | `accepted` `rejected` | 必須 | `accepted`、`rejected` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cloud_colab_owner_required`: 本人だけができます。
- `invalid_cloud_request`: 頼む中身の形が違います。

## 移る先

`#cloud-aws`、`#cloud-colab`、`#cloud-work`
