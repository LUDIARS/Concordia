---
type: interface
title: "辞書と差し込みの API"
service: concordia
domain: http-interface
status: implemented
updated: 2026-12-25
---

# 辞書と差し込みの API

一覧と共通の決まりは [README.md](README.md)。Nexus が辞書を受け取る口 (`/v1/nexus/dictionary`) は別の定義書にある。

## 共通

| 項目 | 内容 |
|---|---|
| 対象 | 組織モードだけ。ソロでは、どの method も 404 `not_found` (`detail` 付き) |
| 認証と認可 | GET は閲覧、ほかは管理。違う口だけ節に書く |
| 旗 | 書くには `CONCORDIA_ORG_WRITE=1`。切なら 503 `org_write_disabled`。DB が無ければ 503 `dictionary_unavailable` |
| 鍵の検査 | 書く本文に鍵やトークンらしい文字列があれば 400 `secret_in_content`。`detail:{reason, line}` に種類と行だけが入り、値は返さない |
| 組織の辞書への写し | 差し込みの文、有効な委託テンプレート、入になっている共通ルール (チームと部署の物は除く) と運用ルール (本社の、巡回でない物) は、旗が入なら、差し込みの文を書いた後と、[`dictionary.list`](#dictionarylist)・[`dictionary.get`](#dictionaryget)・Nexus の受け取りのときに、組織の辞書の新しい版になる。GET でも版が増えることがある |
| 本文の「厳密」「緩い」 | 厳密は知らない鍵を 400 にする。緩いは黙って捨てる |
| 時刻 | 断りが無ければ epoch ms の整数。運用ルールとスキルの記録は秒 |
| 長さ | 断りの無い「文字」は UTF-16 の単位で数える |

どの口も DB だけで答える。外のサービスは呼ばない。

## 補足

写していない口は 404 `not_ported`: `/v1/rules` の `sources`・`knowledge`・`runs`・`preview`・`learning` など、
`/v1/library` の `analyze`・`archive`・`restore`、`/v1/developer-tools/execute`。

## rules.list

| 項目 | 内容 |
|---|---|
| 目的 | 全員・チーム・部署の共通ルール (してよい事、してはいけない事) を読む |
| 口 | `GET /v1/harness-rules` |
| 副作用 | なし |

要求 (query):

| 項目 | 内容 |
|---|---|
| `all=1` | 切のルールも含める |
| `team_id` | 全体のルールと、そのチームのルールだけにする。省くと**チームのルールが全部**出る |
| `department_id` | その部署のルールを足す。省くと部署のルールは出ない |
| `scope=all` | チームも部署も全部出す |

応答 200: `rules[]`。項目は `id`、`kind` (`allow` / `block`)、`title`、`description`、`enabled`、`builtin` (真偽)、`sort_order`、`team_id`・`department_id` (null あり)、`created_at`、`updated_at`。

| 入力・状況 | 期待結果 |
|---|---|
| 指定なし | 部署のルールは出ない (テスト済み: `dictionary_test.cpp`) |
| ソロ | 404 (同上) |

## rules.create

| 項目 | 内容 |
|---|---|
| 目的 | 共通ルールを足す |
| 口 | `POST /v1/harness-rules` |
| 副作用 | 1 行を足す。全体のルールは、次の写しで組織の辞書の `policy.<id>` になる |

要求 (緩い):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `kind` | 列挙 | 必須 | `allow` / `block` |
| `description` | 文字列 | 必須 | 1〜8000 文字 |
| `title` | 文字列 | 任意 | 120 文字まで |
| `enabled` / `sort_order` | 真偽 / 整数 | 任意 | |
| `team_id`、`department_id` | 文字列か null | 任意 | 1〜200 文字。両方は不可。**あるかは確かめない** |

応答 201: `rule`。`id` は Concordia が付ける UUID。エラー: 400 `invalid_body`、`secret_in_content`。
状態: 番号を渡す欄が無く、送り直すと 2 つできる。結果が不明なら一覧で確かめる。

| 入力・状況 | 期待結果 |
|---|---|
| 正しい本文 | 201 (テスト済み: `dictionary_test.cpp`) |
| `team_id` と `department_id` の両方 | 400 (同上) |

## rules.update と rules.delete

| 項目 | 内容 |
|---|---|
| 目的 | 共通ルールを直す、消す |
| 口 | `PATCH /v1/harness-rules/:id`、`DELETE /v1/harness-rules/:id` |
| 副作用 | 1 行を直す・消す。次の写しで、組織の辞書に新しい版か「消した」版が付く。切にしても「消した」版になる |

`PATCH` の要求 (緩い、すべて任意): `kind`、`title`、`description`、`enabled`、`sort_order`。値域は作るときと同じ。`team_id` と `department_id` は**黙って捨てる**ので、範囲は変えられない。

応答 200: `rule` / `ok: true`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_body`、`secret_in_content` | 400 | 形が違う、鍵がある | 直す |
| `not_found` | 404 | 無い | 読み直す |
| `builtin_cannot_delete` | 409 | 初めから持つルール | `enabled: false` にする |

状態: 版の確かめは無く、後から書いた方が残る。どちらも送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| 初めから持つルールを消す | 409 (テスト済み: `dictionary_test.cpp`) |

## operation-rules.list

| 項目 | 内容 |
|---|---|
| 目的 | 運用ルール (時刻や出来事で動く AI への指示) を読む。C++ 版は一覧と編集だけで、ルールを動かさない |
| 口 | `GET /v1/rules` |
| 副作用 | なし |

要求 (query): `subsidiary_id` か `head_office=1` のどちらか。省くと全部。

応答 200: `rules[]`、新しい順。**消したルールも出る**。形は次のとおり。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`instructions`、`added_by` | 文字列 | |
| `trigger_type` / `tick_sec` / `event_kind` | `tick`・`event` / 整数か null / 文字列か null | |
| `description`、`target`、`subsidiary_id` | 文字列か null | |
| `conditions` / `action_config` | 配列 / object か null | 読めなければ、保存した文字列のまま |
| `cooldown_sec`、`config_version`、`revision` | 整数 | `config_version` は 1 / 2 (巡回) |
| `enabled` / `execution_mode` | 真偽 / `legacy-observe`・`patrol` | |
| `added_at`、`removed_at`、`last_fired_at`、`next_due_at`、`last_attempt_at`、`last_posted_at` | 整数か null | 秒 |
| `removed_by`、`removed_reason` | 文字列か null | |
| `readiness` | `{runnable, reason}` | `runnable` はいつも `false` |
| `effective_config`、`last_run` | null | C++ 版は持たない |

エラー: 両方を渡すと 400。`error` は文 (`subsidiary_id and head_office are exclusive`)。

| 入力・状況 | 期待結果 |
|---|---|
| `head_office=1` | 本社のルールだけ (テスト済み: `dictionary_test.cpp`) |

## operation-rules.create

| 項目 | 内容 |
|---|---|
| 目的 | 運用ルールを作る |
| 口 | `PUT /v1/rules` |
| 副作用 | 1 行と最初の版と記録を書く。本社の入のルールは、次の写しで組織の辞書の `operation.<id>` になる |

要求 (緩い):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `id` | 文字列 | 必須 | 1〜64 文字。英数字で始まり、英数字と `.` `_` `-` だけ。前からあるルールには、ほかの字の名前が残りうる |
| `trigger_type` | 列挙 | 必須 | `tick` / `event` |
| `instructions` | 文字列 | 必須 | 1〜4000 文字 |
| `tick_sec` | 整数か null | `tick` で必須 | 5〜86400 |
| `event_kind` | 文字列か null | `event` で必須 | [`operation-rules.event-kinds`](#operation-rulesversionsoperation-ruleslogoperation-rulesevent-kinds) の 1 つ |
| `conditions` | 配列 | 任意 | 既定は空 |
| `target` | 文字列か null | 任意 | `chitchat`、`consultation`、`報告`、`ぼやき`、`system`、`genius` か空 |
| `cooldown_sec` | 整数 | 任意 | 0〜86400。既定 60 |
| `enabled`、`description` | 真偽、文字列か null | 任意 | `enabled` の既定は `true` |
| `subsidiary_id` | 文字列か null | 任意 | 1〜64 文字。ある子会社 |
| `config_version` / `action_config` | 1・2 / object か null | 任意 | 2 は書けない。`action_config` は受けて捨てる |

応答 200 (201 ではない): `rule`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| 検査の理由の一覧 (JSON の文字列) | 400 | 形が違う。`invalid_body` ではない | 直す |
| `invalid_subsidiary` / `secret_in_content` | 400 | 子会社が無い (`reason`) / 鍵がある | 直す |
| `id already exists; use PATCH /:id to update` | 409 | 同じ `id` がある。**消したルールの `id` も使えず、直すこともできない** | 別の `id` にする |
| `rule_review_failed` | 422 | 起動の条件、`target`、使えない言葉。`reason` に文 | 直す |
| `patrol_unavailable` | 503 | `config_version: 2` | TS 版で扱う |

状態: `id` を呼ぶ側が決めるので、送り直しても二重にならない (409)。

| 入力・状況 | 期待結果 |
|---|---|
| 正しい本文 / 使えない言葉 | 200 / 422 (テスト済み: `dictionary_test.cpp`) |
| `id` が日本語、空白を含む、`-` で始まる | 400。テスト済み: `dictionary_test.cpp` |

## operation-rules.update

| 項目 | 内容 |
|---|---|
| 目的 | 運用ルールを直す |
| 口 | `PATCH /v1/rules/:id` |
| 副作用 | 1 行を直し、`revision` を 1 つ上げ、版を残す |

要求 (緩い、すべて任意): [`operation-rules.create`](#operation-rulescreate) の項目から `id` と `enabled` を除いた物と、`expected_revision` (1 以上)。`enabled` は**黙って捨てる**。応答 200: `rule`。

エラー: 作るときの 400・422・503 に加えて、次の物。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `not_found` | 404 | 無いか、消した | 読み直す |
| `revision_conflict` | 409 | `expected_revision` が今と違う。`revision` に今の値 | 読み直して直す |
| `expected_revision_required` | 428 | 巡回のルールで `expected_revision` が無い | 付ける。ただし、続けて 503 になる |

状態: `expected_revision` を渡せば、2 回目は 409 で止まる。渡さなければ、送り直すたびに版が増える。

| 入力・状況 | 期待結果 |
|---|---|
| 古い `expected_revision` | 409 (テスト済み: `dictionary_test.cpp`) |

## operation-rules.delete

| 項目 | 内容 |
|---|---|
| 目的 | 運用ルールを止めて、消した印を付ける。行は残り、戻す口は無い |
| 口 | `DELETE /v1/rules/:id` |
| 副作用 | 印と記録を書く。次の写しで、組織の辞書に「消した」版が付く |

要求: 本文は任意で `reason` (文字列)。応答 200: `ok: true`。エラー: 404 `not_found` (行が無いときだけ)。
状態: 消したルールへ送り直しても 200 だが、消した時刻と理由を**上書きする**。

| 入力・状況 | 期待結果 |
|---|---|
| あるルール | 200。一覧には `removed_at` 付きで残る (テスト済み: `dictionary_test.cpp`) |

## operation-rules.toggle

| 項目 | 内容 |
|---|---|
| 目的 | 運用ルールの入と切を入れ替える |
| 口 | `POST /v1/rules/:id/toggle` |
| 副作用 | `enabled` を逆にし、記録を残す |

要求の本文は読まない。応答 200: `rule`。
エラー: 404 `not_found`。入にするときだけ、422 `rule_review_failed` と、巡回のルールの 503 `patrol_unavailable`。

状態: **送り直すと元に戻る。** 切断や 5xx の後は、一覧で `enabled` を確かめてから決める。

| 入力・状況 | 期待結果 |
|---|---|
| 2 回送る | 元の値 (テスト済み: `dictionary_test.cpp`) |

## operation-rules.rollback

| 項目 | 内容 |
|---|---|
| 目的 | 前の版の定義へ戻す。`enabled` と `subsidiary_id` は戻らない |
| 口 | `POST /v1/rules/:id/rollback` |
| 副作用 | 前の定義で新しい版を作る |

要求 (緩い): `expected_revision`、`to_revision` (どちらも 1 以上、必須)。応答 200: `rule`。

エラー: 400 (理由の一覧の文字列)、404 `not_found`、404 `revision_not_found`、409 `revision_conflict`、422 `rule_review_failed`、503 `patrol_unavailable`。
状態: 送り直しは 409 で止まる。

| 入力・状況 | 期待結果 |
|---|---|
| 無い `to_revision` | 404 `revision_not_found` (テスト済み: `dictionary_test.cpp`) |

## operation-rules.versions、operation-rules.log、operation-rules.event-kinds

| 項目 | 内容 |
|---|---|
| 目的 | 1 つのルールの版、全部のルールの変更の記録、使える出来事の名前を読む |
| 口 | `GET /v1/rules/:id/versions`、`GET /v1/rules/log`、`GET /v1/rules/event-kinds` |
| 副作用 | なし |

要求: `log` の `limit` (1〜200。範囲の外は端に丸め、整数でなければ 100)。

応答 200:

| 口 | 形 |
|---|---|
| `versions` | `versions:{revision, actor, note, created_at, snapshot}[]`、新しい 50 件。**無い `id` でも 200 の空** |
| `log` | `logs:{id, ts, rule_id, action, detail, actor}[]`、7 日分。`action` は `add` / `error` / `remove` |
| `event-kinds` | `event_kinds:文字列[]`。`*`、`session.started`、`session.ended`、`session.lost`、`session.event`、`chat.posted`、`task.enqueued`、`skill.snapshot`、`report.generated`、`rule.changed`、`service.event` |

`log` と `event-kinds` は、同じ名前の `id` のルールより先に当たる (`/v1/rules/log/versions` は `id` が `log` のルール)。

| 入力・状況 | 期待結果 |
|---|---|
| 2 回直したルールの `versions` | 直した順に残る (テスト済み: `dictionary_test.cpp`) |

## skills.list と skills.history

| 項目 | 内容 |
|---|---|
| 目的 | リポジトリごとのスキルの写しと、その履歴を読む |
| 口 | `GET /v1/skills`、`GET /v1/skills/history` |
| 副作用 | なし |

要求 (`history` の query): `repo_path` (必須)、`skill_name` (既定 `concordia`)。

応答 200: `skills` は最新の写し、`catalog` と `catalog_scanned_at` は [`skills.catalog`](#skillscatalog-と-skillsrefresh) と同じ物。`history` は新しい 50 件。写し 1 件の形:

| 項目 | 型 |
|---|---|
| `id`、`ts` (秒)、`size_bytes`、`line_count`、`section_count` | 整数 |
| `repo_origin` | 文字列か null |
| `repo_path`、`skill_name`、`content_hash` | 文字列 |
| `source` | `setup` / `self-update` / `external` / `hook` |
| `poison_score`、`growth_score` | 数 |
| `poison_reasons`、`growth_notes` | 文字列の配列 |
| `content_preview` | 文字列。初めの 1500 文字 |

エラー: `repo_path` が無ければ 400。`error` は文 (`repo_path required`)。

| 入力・状況 | 期待結果 |
|---|---|
| 記録の無い `skill_name` | 200、空の配列 (テスト済み: `dictionary_test.cpp`) |
| `repo_path` を省く | 400 (テスト済み: `dictionary_test.cpp`) |

## skills.catalog と skills.refresh

| 項目 | 内容 |
|---|---|
| 目的 | この機械のスキルとコマンドの一覧を読む、読み直す |
| 口 | `GET /v1/skills/catalog`、`POST /v1/skills/refresh` |
| 副作用 | `refresh` はフォルダを調べ直し、一覧の写しを入れ替える。DB は変えない |

応答 200 (どちらも同じ形): `skills:{name, description, path, source, rwf}[]`、`scanned_at:整数`、`notes:文字列[]`。`source` は `skills` / `commands` / `user`。`path` はこの機械の中の場所。

状態: `refresh` は送り直してよい。答えるまでフォルダを調べるので、その間はほかの要求も待つ。

| 入力・状況 | 期待結果 |
|---|---|
| 初めての `refresh` | 200。前は空だった `catalog` に出る (テスト済み: `dictionary_test.cpp`) |

## skills.snapshot

| 項目 | 内容 |
|---|---|
| 目的 | スキルの今の文を、写しとして残す |
| 口 | `POST /v1/skills/snapshot` |
| 副作用 | 前と違うときだけ 1 行を足す |

要求 (緩い): `repo_path` (1 文字以上、必須)、`skill_name` (1〜64 文字、必須)、`content` (200000 文字まで、必須。空も可)、`repo_origin` (文字列か null)、`source` (既定 `hook`)。

応答 200: `snapshot`。前と同じ中身なら `skipped: "no_change"` が付き、行は増えない。
エラー: 400。`error` は検査の理由の一覧 (JSON の文字列)。`secret_in_content` もある。
状態: 同じ本文は送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ中身を 2 回 | 2 回目は `skipped` (テスト済み: `dictionary_test.cpp`) |

## dictionary.list

| 項目 | 内容 |
|---|---|
| 目的 | 組織が配る物の一覧と、拠点ごとの入り具合を読む |
| 口 | `GET /v1/dictionary` |
| 認証と認可 | 閲覧。鍵は `dictionary:read` |
| 副作用 | ほかの口で変わった物の、新しい版を足す (旗が入のとき) |

要求 (query): `kind`、`include_removed=1`。`kind` は `hook`、`inject`、`rule`、`setting`、`skill`、`template`、`tool`。

応答 200: `kinds:文字列[]`、`items[]`、`withheld:{kind, name, reason}[]` (鍵らしい文字列があるため配らない物)。`items` 1 件の形:

| 項目 | 型 | 内容 |
|---|---|---|
| `seq`、`version`、`size_bytes`、`created_at` | 整数 | |
| `kind`、`name`、`title`、`summary`、`sha256`、`actor` | 文字列 | |
| `note` | 文字列 | |
| `meta` | object | |
| `executable`、`removed` | 真偽 | |
| `managed_by` | 列挙 | `dictionary` / `inject-sources` / `harness-rules` / `rules` / `delegation-templates` |
| `origin` | 列挙 | `organization` / `builtin` |
| `edit_at` | 文字列 | 直す口の path。`rule` と初めから持つ `inject` は、元の口を指す |
| `installs` | object | `current`、`outdated`、`orphaned`、`declined`、`removed` の拠点の数 |

エラー: 400 `unknown_kind` (`kinds` に使える値)。

| 入力・状況 | 期待結果 |
|---|---|
| 鍵の入ったルール | `items` に出ず、`withheld` に出る (テスト済み: `dictionary_sharing_test.cpp`) |

## dictionary.installs

| 項目 | 内容 |
|---|---|
| 目的 | 誰がどの版を入れたか、断ったかを読む |
| 口 | `GET /v1/dictionary/installs` |
| 認証と認可 | 閲覧。鍵は `dictionary:read` |
| 副作用 | なし |

要求 (query): `site_id`、`kind`、`name`。どれも任意。知らない値は空になる。

応答 200:

| 項目 | 形 |
|---|---|
| `sites` | `{site_id, name:文字列か null, status, items[]}`。`status` は拠点の状態で、登録に無ければ `unknown` |
| `sites[].items` | `kind`、`name`、`latest_version`、`state`、`installed_version`、`installed_at`、`declined_version`、`declined_reason`、`declined_at` (後の 5 つは null あり)。`state` は `current` / `outdated` / `orphaned` / `declined` / `removed` |
| `no_reply` | `{site_id, name}[]`。まだ返事の無い動いている拠点。絞り込むと空 |

| 入力・状況 | 期待結果 |
|---|---|
| 古い版を入れた拠点 | `outdated` (テスト済み: `dictionary_sharing_test.cpp`) |

## dictionary.get

| 項目 | 内容 |
|---|---|
| 目的 | 1 つの物の今の中身と、版の一覧を読む |
| 口 | `GET /v1/dictionary/:kind/:name` |
| 認証と認可 | 閲覧。鍵は `dictionary:read` |
| 副作用 | [`dictionary.list`](#dictionarylist) と同じ |

要求: `:name` は、英数字と `.` `_` `-` 以外があれば百分率の符号にする。

応答 200: `item` は一覧の形から `installs` を除き、`content` (文字列) と、`hook`・`setting`・`template`・`tool` の `parsed` (読んだ JSON) を足した物。`versions[]` は中身の無い版の一覧。消した物も `removed: true` で返る。

エラー: 404 `unknown_kind` (`kinds` 付き)、404 `not_found`。

| 入力・状況 | 期待結果 |
|---|---|
| ある物 / 無い物 | 200 / 404 (テスト済み: `dictionary_sharing_test.cpp`) |

## dictionary.version

| 項目 | 内容 |
|---|---|
| 目的 | 前の版の中身を読む |
| 口 | `GET /v1/dictionary/:kind/:name/versions/:version` |
| 副作用 | なし |

応答 200: `item`。[`dictionary.get`](#dictionaryget) と同じ形。
エラー: 400 `invalid_version` (1 以上の整数でない)、404 `unknown_kind`、404 `version_not_found`。

| 入力・状況 | 期待結果 |
|---|---|
| 版 0 | 400 |
| 無い版 | 404 `version_not_found` (テスト済み: `dictionary_sharing_test.cpp`) |

## dictionary.put

| 項目 | 内容 |
|---|---|
| 目的 | 組織が配る物を作る、新しい版にする |
| 口 | `PUT /v1/dictionary/:kind/:name` |
| 認証と認可 | 管理。鍵でも呼べるが、人の鍵だけで、AI の鍵は 403 `human_only` |
| 大きさ | 中身 256 KiB。超えると 400 `content_too_large` (`max_bytes` 付き) |
| 副作用 | 版を 1 つ足す。`template` は委託テンプレートの表も書く |

名前: 小文字の英字か数字で始まり、小文字の英数字と `-` `_` `.` の 100 字まで。`template` は英字で始まり、`.` は使えず、64 字まで。

要求 (厳密):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `content` | 種類ごと | 必須 | 下の表 |
| `title` / `summary` / `note` | 文字列 | 任意 | 1〜200 / 2000 まで / 500 まで。`skill` の題と説明は、省くと文の頭書きから取る |
| `expected_version` | 整数 | 任意 | 今の版。新しい物は 0 (既定)。**消した物を作り直すときは、消した版の番号** |

| `kind` | `content` |
|---|---|
| `skill` / `inject` | 文字列。1〜200000 / 1〜32768 文字 |
| `hook` | `event` (英字 64 まで、必須)、`command` (8000 まで、必須)、`matcher` (200 まで)、`timeout_sec` (1〜600)、`providers` |
| `tool` | `type` が `mcp` なら `transport` (`stdio` は `command` が要る、`http` は `url` が要る)、`args`、`env` (名前だけ)。`command` なら `usage`。`script` なら `language` (`bash` / `powershell` / `node` / `python`)、`body` (200000 まで)、`arguments`、`permissions`、`project_codes`。共通で `owner`、`effect`、`preparation`、`install`、`providers` |
| `setting` | `target` (`claude-code` / `codex-cli` / `nexus`)、`values` (object) |
| `template` | `prompt_template` (20000 まで、必須)、`provider` (既定 `claude`)、`model_role` (`opus` / `sonnet` / `haiku` / `fable`。`claude` では必須、ほかでは不可)、`reasoning_effort`、`input_schema`、`category` (`employee` / `freelancer` / `parttimer` / `test-qa`)、`project`、`emoji`、`call_only`、`review_only` |

`providers` は `claude-code` と `codex-cli` から 1〜2 件。

応答: `expected_version` が 0 なら 201、ほかは 200。`item`。今と同じ中身なら版は増えない。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_name`、`invalid_body`、`secret_in_content` | 400 | 名前、形、鍵 | 直す |
| `unknown_kind` | 404 | 種類が違う | 直す |
| `version_conflict` | 409 | 今の版と違う。`current` に今の行か null | 読み直して直す |
| `edit_elsewhere` | 409 | `rule` の全部と、初めから持つ `inject`。`edit_at` に直す口 | その口で直す |

状態: 送り直しは、書けていれば 409 で止まる。409 の `current` の `sha256` が送った物と同じなら、書けている。

| 入力・状況 | 期待結果 |
|---|---|
| 新しいスキル / 古い `expected_version` | 201 / 409 (テスト済み: `dictionary_sharing_test.cpp`) |
| `cli` から `hook`・`tool`・`setting`・`template` | 400。道具が `content` を文字列で送るため |

## dictionary.delete

| 項目 | 内容 |
|---|---|
| 目的 | 配るのをやめる。前の版は残る |
| 口 | `DELETE /v1/dictionary/:kind/:name` |
| 副作用 | 「消した」版を足す。拠点に入った物は、本人の Nexus が外すまで残る |

要求 (厳密): `expected_version` (1 以上、必須)、`note` (500 文字まで)。応答 200: `item` (`removed: true`)。

エラー: 400 `invalid_body`、404 `not_found`・`unknown_kind`、409 `version_conflict`・`edit_elsewhere`・`already_removed`。
状態: 送り直しは 409 `version_conflict` で止まる。`current.removed` が真なら、消えている。

| 入力・状況 | 期待結果 |
|---|---|
| 今の版を渡す | 200 (テスト済み: `dictionary_sharing_test.cpp`) |

## dictionary.restore

| 項目 | 内容 |
|---|---|
| 目的 | 前の版の中身で、新しい版を作る。消した物を戻すのにも使う |
| 口 | `POST /v1/dictionary/:kind/:name/restore` |
| 認証と認可 | [`dictionary.put`](#dictionaryput) と同じ |
| 副作用 | 版を 1 つ足す |

要求 (厳密): `version` (戻す版、1 以上、必須)、`expected_version` (今の版、1 以上、必須)、`note` (500 文字まで)。応答 200: `item`。

エラー: 400 `invalid_body`、404 `not_found`・`unknown_kind`・`version_not_found` (「消した」版も)、409 `version_conflict`・`edit_elsewhere`。
状態: 送り直しは 409 で止まる。

| 入力・状況 | 期待結果 |
|---|---|
| 消した物を前の版へ | 200。新しい番号 (テスト済み: `dictionary_sharing_test.cpp`) |

## inject-manuals.list と inject-manuals.put

| 項目 | 内容 |
|---|---|
| 目的 | 仕事の種類ごとの、委託に差し込む手引きを読む、書く |
| 口 | `GET /v1/admin/inject-manuals`、`PUT /v1/admin/inject-manuals/:kind` |
| 副作用 | `PUT` は手引きを置き換え、版と組織の辞書へ残す |

`:kind` は `設計相談`、`実装`、`レビュー`、`テスト`、`雑用` (百分率の符号にする)。
要求 (緩い): `content` (文字列、必須、UTF-8 で 32 KiB まで。空も可)。

応答 200: `manuals:{kind, content, updated_at}[]` / `manual` (同じ形の 1 件)。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `unknown_kind` | 400 | 種類が違う。`kinds` に使える値 | 直す |
| `invalid_body`、`content_too_large`、`secret_in_content` | 400 | 形、大きさ (`max_bytes`)、鍵 | 直す |

状態: 版の確かめは無く、後から書いた方が残る。確かめたいときは [`inject-sources.put`](#inject-sourcesput-と-inject-sourcesrestore) の `delegation.manual.*` を使う。送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| 知らない種類 | 400 (テスト済み: `dictionary_more_test.cpp`) |

## inject-sources.list と inject-sources.get

| 項目 | 内容 |
|---|---|
| 目的 | AI へ差し込む文の置き場を、仕事の流れごとに読む |
| 口 | `GET /v1/admin/inject-sources`、`GET /v1/admin/inject-sources/:id` |
| 副作用 | なし |

応答 200: 一覧は `workflows:{id, label, cases:{id, label}[]}[]` (`session`、`delegation`、`rules`) と `sources[]`。1 件は `source`。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`label`、`workflow`、`case` | 文字列 | |
| `target_kind` | 列挙 | `builder` / `manual` / `file` / `template` |
| `origin` | 列挙 | `builtin_override` / `inject_manuals` / `repo_file` / `delegation_templates` |
| `apply_scope`、`scope_kind`、`apply_when` | 文字列 | 後の 2 つは無いことがある |
| `placeholders`、`required_placeholders` | 文字列の配列 | 使える差し込み欄、必ず要る欄 |
| `max_bytes` / `restorable` | 32768 / 真偽 | |
| `content`、`revision` | 文字列 | 1 件だけ。`revision` は中身の SHA-256 |
| `history_version_id` | 整数か null | 1 件だけ |
| `source_path`、`updated_at` | 文字列、整数 | あるときだけ |

エラー: 404 `unknown_target`。本文が 128 KiB を超えると 413 `request_too_large` (この組の全部の口)。

| 入力・状況 | 期待結果 |
|---|---|
| 無い `id` | 404 (テスト済み: `dictionary_more_test.cpp`) |

## inject-sources.put と inject-sources.restore

| 項目 | 内容 |
|---|---|
| 目的 | 差し込む文を直す、初めの文へ戻す |
| 口 | `PUT /v1/admin/inject-sources/:id`、`POST /v1/admin/inject-sources/:id/restore` |
| 副作用 | 文を書き、版を残し、組織の辞書へ写す |

要求 (厳密): `expected_revision` (読んだ `revision` の 64 字、必須)、`expected_version_id` (読んだ `history_version_id` か null)。`PUT` は `content` (UTF-8 で 32 KiB まで、必須) も。

応答 200: `source`。書いた後の形。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_body`、`secret_in_content` | 400 | 形、鍵 | 直す |
| `invalid_placeholders` | 400 | `detail:{unknown[], missing[]}` | 差し込み欄を直す |
| `content_too_large` | 400 | `detail.max_bytes` | 短くする |
| `restore_unavailable` | 400 | 初めの文を持たない | 版から戻す |
| `unknown_target` | 404 | 無い | 読み直す |
| `revision_conflict` | 409 | ほかの人が先に書いた。`source` に今の形 | 今の形を見て直す |
| `file_outcome_unknown` | 409 | 前のファイルへの書き込みの結果が不明 | [結果を決める](#inject-sourcesrestore-version-と-inject-sourcesresolve-file-outcome) |

状態: 送り直しは 409 で止まる。`source.content` が送った文と同じなら、書けている。

| 入力・状況 | 期待結果 |
|---|---|
| 要る差し込み欄を消した文 | 400 (テスト済み: `dictionary_more_test.cpp`) |
| 古い `expected_revision` | 409 (同上) |

## inject-sources.history と inject-sources.history-version

| 項目 | 内容 |
|---|---|
| 目的 | 差し込む文の前の版を読む |
| 口 | `GET /v1/admin/inject-sources/:id/history`、`GET /v1/admin/inject-sources/:id/history/:version` |
| 副作用 | `history` は、今の文が版に無ければ足す (旗が入のとき) |

要求 (`history` の query): `limit` (1〜50、既定 20)、`before` (版の ID。それより前)。

応答 200: `history` は `versions[]`、`next_before` (続きが無ければ null)、`pending` (結果の不明な書き込みか null)。1 件は `version` と `parent` (前の版か null)。
版の項目は `version_id`、`target_id`、`parent_version_id` (null あり)、`revision`、`actor`、`change_kind`、`created_at`、`operation_id` (null あり)。1 件のときは `content` も。

エラー: 400 `invalid_pagination`、400 `invalid_version`、404 `unknown_target`、404 `unknown_version`。

| 入力・状況 | 期待結果 |
|---|---|
| `limit=51` | 400 (テスト済み: `dictionary_more_test.cpp`) |

## inject-sources.restore-version と inject-sources.resolve-file-outcome

| 項目 | 内容 |
|---|---|
| 目的 | 前の版の文へ戻す。ファイルへの書き込みが途中で止まったとき、今の文を正しい結果として決める |
| 口 | `POST /v1/admin/inject-sources/:id/history/:version/restore`、`POST /v1/admin/inject-sources/:id/history/file-outcome/resolve` |
| 副作用 | 前者は文と版を書く。後者は不明の印を外し、今の文を版にする |

要求 (厳密): `expected_revision` と `expected_version_id` は [`inject-sources.put`](#inject-sourcesput-と-inject-sourcesrestore) と同じ。後者は `operation_id` (`history` の `pending` の UUID、必須) も。

応答 200: `source`。
エラー: [`inject-sources.put`](#inject-sourcesput-と-inject-sourcesrestore) と同じ物に、400 `invalid_version`、400 `file_target_required` (ファイルでない)、404 `unknown_version`、409 `operation_not_pending` (`source` 付き) を足す。
状態: 送り直しは 409 で止まる。

| 入力・状況 | 期待結果 |
|---|---|
| 無い版 | 404 `unknown_version` (テスト済み: `dictionary_more_test.cpp`) |
| 終わった `operation_id` | 409 `operation_not_pending` (同上) |

## use-cases.list、use-cases.formats、use-cases.get

| 項目 | 内容 |
|---|---|
| 目的 | 部署に付ける仕事の型 (ユースケース) と、その雛形を読む |
| 口 | `GET /v1/use-cases`、`GET /v1/use-cases/formats`、`GET /v1/use-cases/:id` |
| 副作用 | なし |

要求 (一覧の query): `include_archived=1`。

応答 200: `use_cases[]` / `formats[]` / `use_case`。`formats` は `{key, name, workMode, useRequesterProfile, intake, summary, preData}` で、`key` は `chores`、`planning-adjustment`、`qa`、`research-report`、`sparring`。ユースケースの形:

| 項目 | 型 |
|---|---|
| `id`、`name`、`slug`、`format`、`format_name`、`summary`、`pre_data` | 文字列 |
| `work_mode` | `edit` / `read-only` |
| `use_requester_profile`、`intake_enabled`、`archived` | 真偽 |
| `archived_at` | 整数か null |
| `created_at`、`updated_at` | 整数 |

エラー: 404 `use_case_not_found`。

| 入力・状況 | 期待結果 |
|---|---|
| 廃止した物 | 一覧には `include_archived=1` のときだけ出る (テスト済み: `dictionary_more_test.cpp`) |

## use-cases.create と use-cases.update

| 項目 | 内容 |
|---|---|
| 目的 | ユースケースを作る、直す |
| 口 | `POST /v1/use-cases`、`PATCH /v1/use-cases/:id` |
| 副作用 | 1 行を書く |

要求 (厳密)。`PATCH` ではすべて任意。作るときに省いた項目は、雛形の値になる。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `name` / `slug` | 文字列 | 必須 | 1〜100 文字 / 小文字の英数字を `-` 1 つでつなぐ 1〜100 文字 |
| `format` | 列挙 | 必須 | 雛形の `key` |
| `summary` / `pre_data` | 文字列 | 任意 | 2000 / 50000 文字まで |
| `work_mode` | 列挙 | 任意 | `edit` / `read-only` |
| `use_requester_profile`、`intake_enabled` | 真偽 | 任意 | |

応答: 201 / 200。`use_case`。
エラー: 400 `invalid_use_case`、`secret_in_content`、404 `use_case_not_found`、409 `use_case_slug_taken`。
状態: 作る口の送り直しは 409 で止まる。直す口は後から書いた方が残り、送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ `slug` | 409 (テスト済み: `dictionary_more_test.cpp`) |

## use-cases.archive、use-cases.restore、use-cases.delete

| 項目 | 内容 |
|---|---|
| 目的 | ユースケースを廃止する、戻す、消す |
| 口 | `POST /v1/use-cases/:id/archive`、`POST /v1/use-cases/:id/restore`、`DELETE /v1/use-cases/:id` |
| 副作用 | `archived_at` を書く、または行を消す。消すと元に戻せない |

要求の本文は使わない。応答 200: `use_case` / `ok: true`。
エラー: 404 `use_case_not_found`、409 `use_case_in_use` (消す口だけ。`references` に使っている部署の数)。
状態: 廃止と戻しは送り直してよい。消す口の 404 は、もう無いという意味。

| 入力・状況 | 期待結果 |
|---|---|
| 部署が使っている物を消す | 409 (テスト済み: `dictionary_more_test.cpp`) |

## corrections.list

| 項目 | 内容 |
|---|---|
| 目的 | 人が直した答え (訂正) を読む |
| 口 | `GET /v1/use-cases/:id/corrections` |
| 副作用 | なし |

要求 (query): `subsidiary_id` (`hq` は本社。省くと全社。**空の値は 0 件**)、`include_inactive=1`。

応答 200: `corrections[]`。項目は `id`、`use_case_id`、`subsidiary_id` (null は本社)、`department_id` と `session_id` (null あり)、`source` (`discord` / `webui` / `api`)、`question`、`correction`、`author`、`active` (真偽ではなく **0 / 1**)、`created_at`、`updated_at`。
エラー: 404 `use_case_not_found`。

| 入力・状況 | 期待結果 |
|---|---|
| `subsidiary_id=hq` | 本社の訂正だけ (テスト済み: `dictionary_more_test.cpp`) |

## corrections.create、corrections.update、corrections.delete

| 項目 | 内容 |
|---|---|
| 目的 | 訂正を足す、直す、消す |
| 口 | `POST /v1/use-cases/:id/corrections`、`PATCH` と `DELETE /v1/use-cases/:id/corrections/:correctionId` |
| 副作用 | 1 行を書く、消す |

要求 (厳密):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `correction` | 文字列 | 足すとき必須 | 1〜8000 文字 |
| `question` | 文字列 | 任意 | 4000 文字まで |
| `author` / `subsidiary_id` | 文字列 / 文字列か null | 任意。足すときだけ | 200 文字まで / 1〜120 文字。会社があるかは確かめない |
| `active` | 真偽 | 任意。直すときだけ | |

応答: 201 `correction` / 200 `correction` / 200 `ok: true`。
エラー: 400 `invalid_correction`、`secret_in_content`、404 `use_case_not_found`、`correction_not_found`。
状態: 足す口は送り直すと 2 つできる。直す口と消す口は送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| 無いユースケースへ足す | 404 (テスト済み: `dictionary_more_test.cpp`) |

## setup.get

| 項目 | 内容 |
|---|---|
| 目的 | 手で入れる人へ、組織の辞書の物と置き場所を案内する。Concordia は何も入れない |
| 口 | `GET /v1/setup` |
| 副作用 | なし |

要求 (query): `provider` (既定 `claude-code`。`codex-cli` も対応。ほかの値は断らず `unsupported` と答える)、`repo_path` (省くと利用者の置き場所)、`repo_origin`。

応答 200:

| 項目 | 内容 |
|---|---|
| `service`、`url`、`provider`、`placement` (`user-level` / `per-repo`)、`skill_version`、`instructions` | 文字列 |
| `hook_support` | `requires-client-hook-support` / `unsupported` |
| `hook_notes`、`hook_settings_target`、`hook_trust` | 文字列 |
| `tools` | `{catalog, items[]}`。`items` は `name`、`title`、`summary`、`version`、`sha256`、`executable`、`content` |
| `install.skills` | `{target_path, content, name, version, sha256}[]` |
| `install.settings_merge.hooks` | 出来事の名前 → 設定へ足す形 |
| `install.hooks`、`install.settings` | 上の `items` と同じ形。`hooks` に `content` は無い |
| `install.skill_snapshot` | 写しの送り先と形 |

| 入力・状況 | 期待結果 |
|---|---|
| `provider=codex-cli` で、`claude-code` だけの Hook | `install.settings_merge.hooks` が空 (テスト済み: `dictionary_sharing_test.cpp`) |

## developer-tools.catalog と developer-tools.commands

| 項目 | 内容 |
|---|---|
| 目的 | 組織の辞書の道具のうち、MCP の道具とコマンドを一覧で読む |
| 口 | `GET /v1/developer-tools/catalog`、`GET /v1/developer-tools/commands` |
| 副作用 | なし。応答は `cache-control: no-store` |

応答 200:

| 口 | 形 |
|---|---|
| `catalog` | `version: 1`、`location`、`mcp_connection`、`tools[]`、`existing` (いつも空)。`tools` は `operation`、`owner`、`effect`、`transport`、`preparation`、`mcp`、`http`、`mcp_required` (いつも `true`)、`version`、`sha256` |
| `commands` | `commands:{name, usage, description}[]` |

一覧にあっても、呼ぶ側の PC に入っているとは限らない。

| 入力・状況 | 期待結果 |
|---|---|
| `type: mcp` の道具 | `catalog` にだけ出る (テスト済み: `dictionary_sharing_test.cpp`) |

## developer-tools.scripts と developer-tools.script-projects

| 項目 | 内容 |
|---|---|
| 目的 | プロジェクトで使えるスクリプトの道具と、選べるプロジェクトを読む |
| 口 | `GET /v1/developer-tools/scripts`、`GET /v1/developer-tools/scripts/projects` |
| 副作用 | なし。応答は `cache-control: no-store` |

要求 (`scripts` の query): `code` (プロジェクトのコード、必須)。

応答 200: `code` と `scripts:{version: 1, id, description, arguments[], requiredPermissions[], digest, verified}[]` / `projects:{code, project}[]`。
`verified` はいつも `false`。C++ 版は中身を確かめない。`project_codes` の無い道具は、どのコードでも出る。

エラー: 400 `project_code_required`、404 `project_code_not_found`。

| 入力・状況 | 期待結果 |
|---|---|
| 無い `code` | 404 (テスト済み: `dictionary_sharing_test.cpp`) |

## library.list、library.content、library.archived

| 項目 | 内容 |
|---|---|
| 目的 | 整理の画面へ、組織の辞書のスキルを出す。各自の PC のメモリとスキルは読まない |
| 口 | `GET /v1/library`、`GET /v1/library/content`、`GET /v1/library/archived` |
| 副作用 | なし |

要求 (query): `source` は `skill:dictionary` だけ。一覧では任意で、違う値なら `sources` が空になる。`content` は `path` (`<名前>/SKILL.md`) も必須。

応答 200:

| 口 | 形 |
|---|---|
| 一覧 | `scannedAt` (秒)、`sources[]`、`summary:{totalSources, totalBlocks, totalBytes, memoryBlocks, skillBlocks}`、`findings:{level, code, message}[]` |
| 一覧の `sources[]` | `id`、`kind`、`sourceKind`、`label`、`rootDir`、`blocks:{id, sourceId, kind, name, title, description, relPath, size_bytes, line_count, mtime (秒), flags}[]` |
| `content` | `path`、`content`、`truncated` (いつも `false`)、`size_bytes` |
| `archived` | `source`、`archived` (いつも空) |

エラー: `error` は code ではなく文。400 `source query required`、400 `source and path required`、404 `source not found`、404 `not found`。

| 入力・状況 | 期待結果 |
|---|---|
| 辞書のスキル | 200 (テスト済み: `dictionary_sharing_test.cpp`) |
| ほかの `source` | 404 `source not found` |
