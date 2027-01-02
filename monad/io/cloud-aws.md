# AWS での実行 (`cloud-aws`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

AWS の実行先で計算を動かします。C++ 版の Cc は作業のセッションを持たないので、ここは動きません。登録したワークフローの仕事は「頼んだ仕事」で見られます。

開く所: `/ui#cloud-aws`。Cc の画面でだけ開ける

受け取る値 (`#cloud-aws?名前=値`): `session`

必須パーツ:

- `aws-targets`: 送り先と長さの上限を見てから始めます。
- `aws-runs`: 費用がかかり続けないように、資源が空いたかを見ます。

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

### `cloud-aws.proposals`

道具が出した、AWS の開始の案。段は `read`。使うパーツ: `aws-proposals`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `GET /v1/delegation/cloud/aws/proposals`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `proposals[].attemptId` | 文字 | 必ず |
| `proposals[].deadline` | ISO 8601 の時刻 | 必ず |
| `proposals[].evidence.destination` | 文字 | 必ず |
| `proposals[].expiresAt` | 時刻 (ミリ秒) | 必ず |
| `proposals[].inputs[].name` | 文字 | 必ず |
| `proposals[].inputs[].value` | 文字 | 必ず |
| `proposals[].runner` | 文字 | 必ず |
| `proposals[].targetId` | 文字 | 必ず |
| `proposals[].taskReference` | 文字 | 必ず |

1 件も無い時: 「案はありません。」、「入れる値はありません。」

断り:

- `cloud_aws_owner_required`: 本人だけができます。
- `cloud_active_session_required`: 動いているセッションからだけ頼めます。

Node 版は inputs を組で返す。名前の決まらない組は画面で並べられないので、組ではなく 1 件ずつの並びで返す。

### `cloud-aws.targets`

AWS の実行先と、動かせる物。段は `read`。使うパーツ: `aws-targets`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `GET /v1/delegation/cloud/aws/targets`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `targets[].id` | 文字 | 必ず |
| `targets[].kind` | `ec2` `fargate` | 必ず |
| `targets[].name` | 文字 | 必ず |
| `targets[].runners[].destination` | 文字 | 必ず |
| `targets[].runners[].id` | 文字 | 必ず |
| `targets[].runners[].inputKeys` | 文字の並び | 必ず |
| `targets[].runners[].maxSeconds` | 整数 | 必ず |
| `targets[].runners[].ready` | 真偽 | 必ず |

1 件も無い時: 「登録した実行先はありません。」、「動かせる物はありません。」

断り:

- `cloud_aws_owner_required`: 本人だけができます。
- `cloud_active_session_required`: 動いているセッションからだけ頼めます。

### `cloud-aws.runs`

AWS で動かした仕事。段は `read`。使うパーツ: `aws-runs`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `GET /v1/delegation/cloud/aws/runs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs[].artifactCollectionConfigured` | 真偽 | 必ず |
| `runs[].artifactVerification` | 並び (空あり) | 必ず |
| `runs[].artifactVerification[].name` | 文字 | 必ず |
| `runs[].artifactVerification[].sha256` | 文字 | 必ず |
| `runs[].artifactVerification[].uri` | 文字 | 必ず |
| `runs[].attemptId` | 文字 | 必ず |
| `runs[].deadline` | ISO 8601 の時刻 | 必ず |
| `runs[].exitCode` | 整数 (空あり) | 必ず |
| `runs[].issue` | 文字 (空あり) | 必ず |
| `runs[].providerState` | 文字 (空あり) | 必ず |
| `runs[].providerTerminal` | `unknown` `running` `succeeded` `failed` `cancelled` | 必ず |
| `runs[].qualityAcceptance` | `pending` `accepted` `rejected` | 必ず |
| `runs[].receipt.operationId` | 文字 | 無い時がある |
| `runs[].resourceRelease` | 文字 | 必ず |
| `runs[].runner` | 文字 | 必ず |
| `runs[].stopProgress` | `none` `requested` `confirmed` | 必ず |
| `runs[].submission` | `unknown` `queued` `submitting` `accepted` `rejected` `discarded` `refused` | 必ず |
| `runs[].targetId` | 文字 | 必ず |

1 件も無い時: 「まだありません。」

断り:

- `cloud_aws_owner_required`: 本人だけができます。
- `cloud_active_session_required`: 動いているセッションからだけ頼めます。

## 行う

### `cloud-aws.accept`

道具が出した開始の案を認めて、AWS で動かす。段は `human`。行う前に確かめる。使うパーツ: `aws-proposals`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/aws/runs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `proposalId` | 文字、100 文字まで | 必須 | `{attemptId}` |
| `ownerApproved` | 真偽 | 必須 | `true` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cloud_aws_owner_required`: 本人だけができます。
- `cloud_active_session_required`: 動いているセッションからだけ頼めます。
- `invalid_cloud_request`: 頼む中身の形が違います。
- `cloud_aws_proposal_expired`: この案は、使える時刻を過ぎています。

Node 版は案の中身を全部送り返す。口が持っている案を番号で指す形にする。

### `cloud-aws.start`

AWS で動かす。段は `human`。行う前に確かめる。使うパーツ: `aws-targets`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/aws/runs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `taskReference` | 文字、200 文字まで | 必須 | 入力欄「Actio のタスク」 |
| `seconds` | 整数 | 必須 | 入力欄「動かす長さ (秒)」 |
| `ownerApproved` | 真偽 | 必須 | 入力欄「公開してよいコードと、秘密でないデータだけを、上の送り先で動かす」 |
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `targetId` | 文字、100 文字まで | 必須 | `{$up.id}` |
| `runner` | 文字、100 文字まで | 必須 | `{id}` |
| `evidence` | 組 | 必須 | `{"code":"public","data":"non_confidential","destination":"{destination}"}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `attemptId` | 文字 | 必ず |

断り:

- `cloud_aws_owner_required`: 本人だけができます。
- `cloud_active_session_required`: 動いているセッションからだけ頼めます。
- `invalid_cloud_request`: 頼む中身の形が違います。

Node 版は依頼の番号 (attemptId) を画面が作って送る。宣言の画面は番号を作れないので、口が決めて返す。送り直しは、画面の口の requestId で 1 度だけにする。期限も、時刻ではなく長さ (seconds) で受ける。動かす物が入力を求める時は、欄の名前が決まらないので、この形では送れない。

### `cloud-aws.stop`

AWS の実行を止めるように頼む。段は `human`。行う前に確かめる。使うパーツ: `aws-runs`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/aws/runs/:id/stop`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `id` | 文字、100 文字まで | 必須 | `{attemptId}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cloud_aws_owner_required`: 本人だけができます。
- `cloud_active_session_required`: 動いているセッションからだけ頼めます。
- `invalid_cloud_request`: 頼む中身の形が違います。

### `cloud-aws.collect`

Drive に置いた成果を確かめる。段は `human`。使うパーツ: `aws-runs`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/aws/runs/:id/collect`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `id` | 文字、100 文字まで | 必須 | `{attemptId}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cloud_aws_owner_required`: 本人だけができます。
- `cloud_active_session_required`: 動いているセッションからだけ頼めます。
- `invalid_cloud_request`: 頼む中身の形が違います。

### `cloud-aws.quality`

AWS の成果を、合格か不合格に決める。段は `human`。行う前に確かめる。使うパーツ: `aws-runs`

**C++ の Cc に、まだ口が無い。** Cc は作業のセッションを持たないので、セッションからクラウドへ出す仕事の口が無い。登録したワークフローの仕事は「頼んだ仕事」で見られる。 想定する口: `POST /v1/delegation/cloud/aws/runs/:id/quality`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `id` | 文字、100 文字まで | 必須 | `{attemptId}` |
| `quality` | `accepted` `rejected` | 必須 | `accepted`、`rejected` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cloud_aws_owner_required`: 本人だけができます。
- `cloud_active_session_required`: 動いているセッションからだけ頼めます。
- `invalid_cloud_request`: 頼む中身の形が違います。

## 移る先

`#cloud-aws`、`#cloud-colab`、`#cloud-work`
