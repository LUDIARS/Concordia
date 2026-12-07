---
type: feature
title: "Project code registry — Cc 所有の空初期レジストリ"
service: concordia
domain: project-code-registry
status: implemented
updated: 2026-12-07
---

# Project code registry

> 所属ドメイン: [`project-code-registry`](../domains/project-code-registry.domain.json)

Concordia が project code とローカル Git repository の対応を SQLite に保持する。
`LUDIARS/PROJECT-CODES.md` は人間向け略称表として残せるが、Cc の repository binding、
session title、forum routing の正本には使わない。

## 契約

- 新規 DB の registry は空で始まり、既存 Markdown 一覧を seed しない。
- code は大文字小文字を区別する。project、repo path、repo origin は重複登録しない。
- 登録時は configured workspace root 内の Git repository を検査し、canonical root を
  Cc が確定する。project と repo origin は省略時に検査結果から補完し、管理 API/UI から
  明示指定された場合は検証済みの表示名・資格情報を含まない GitHub URL で上書きできる。
- 同じ code と同じ repository の再登録は成功扱いにして、異なる対応への上書きは拒否する。
- API と Discord command から追加でき、追加直後の repository binding に再起動なしで効く。
- 自動削除・自動 import は行わない。

## 操作面

- `GET /v1/project-codes` — 登録一覧。
- `POST /v1/project-codes { code, repo_path, project?, repo_origin?, added_by? }` — 検証済み登録。
- `/project-code add code:<code> repo:<absolute-path>` — 管理職向け Discord command。
- `/project-code list` と `/projects` — 現在の DB 正本を表示。

### 登録元の照会 (CC-PCR-ORIGIN-01)

他のサービスが Concordia の DB を直接開かずに、project code の登録元 (GitHub の URL) を確かめるための
読み取り専用の口。Revisor の Praesidium が Structor のヘッダの出所を確かめるのに使う。

- `GET /v1/project-codes/:code/origin` — `{ code, repo_origin }` だけを返す。code は大文字小文字を区別する。
- `repo_origin` は資格情報を含まない GitHub の URL のときだけ返し、未設定や GitHub の形でない保存値は `null` にする。
  パス・監査項目・通知設定・所属は返さない。
- code の形が違えば 400 `invalid_project_code`、登録が無ければ 404 `project_code_not_found`。
- 書き込みはしない。ほかの `/v1` の読み取り (`GET /v1/project-codes/admin` など) と同じく loopback の
  信頼境界に置き、管理トークンは求めない (管理トークンは書き込みの口だけに付ける)。

### 管理 UI

- **CC-PCR-WORKFLOW-01** (UX-CC-W1 / S1、CC-INV-04): Revisor が登録状態を所有し、Cc はその
  workflow をミラーする。取得済み一覧に登録がなければ表示と保存値を `null` にする。
  取得不能なら保存値を維持する。登録済みで workflow 省略の場合だけ `revisor` を既定とする。
  再度一覧を読んでも未登録の保存値を `revisor` に戻さない。変更 API の登録必須条件は維持する。

- `GET /v1/project-codes/admin` は loopback 管理面に、監査項目、repo origin、所属チーム、
  所属会社、Revisor workflow を含む一覧を返す。応答は Revisor を待たない (目標 100ms 以内)。
  Revisor 登録一覧は直近の成功結果を返し、30 秒より古ければ裏で 1 本だけ取り直す。
  未取得時は最大 50ms だけ待ち、取れなければ `revisor_available: false` (unknown) で返す。
  5 分より古い成功結果は使わない。`PUT .../revisor-workflow` の成功後はキャッシュを捨てる。
  push 可否判定はこのキャッシュを使わず、毎回 Revisor へ問い合わせる。
- 管理 UI の新規登録では project、GitHub URL、Revisor workflow を任意指定できる。
  workflow は registry 登録後に既存の Revisor repository へ設定し、未登録・到達不能なら
  registry 登録を維持したままモード設定の失敗を表示する。
- `PATCH /v1/project-codes/:code` は code / project / repo path / repo origin を部分更新する。
  repo path を変える場合は登録時と同じ workspace・Git repository 検査を必須とする。
- 同じ PATCH はデプロイ / リリース通知の明示設定（`deploy_notification` / `release_notification`）を
  個別に受け、省略したイベントは変えない。一覧の `subsidiaries` は `{ id, name, enabled }` だけを返し、
  子会社の Bot token や Webhook URL は返さない。詳細は
  [プロジェクト別デプロイ・リリース通知設定](project-notification-preferences.md)。
- project または repo origin を変更した場合、`subsidiary_projects` / `team_repos` の既存の
  複数割当をすべて新しい識別子へ引き継ぐ。登録を削除した場合は、対応する割当行を残さない。
- `PUT .../team { team_ids }` と `PUT .../subsidiary { subsidiary_ids }` は複数割当を置き換える。
  空配列はそれぞれ無所属・本社のみを表す。既存の多対多契約を単一所属へ縮退させない。
- `PUT .../revisor-workflow` は既存の Revisor repository 登録を round-trip し、登録テストを
  保持したまま workflow だけを変更する。Revisor の変更系契約どおり workflow token と
  Concordia actor identity を付け、token 未設定・未登録・到達不能は明示的に失敗する。
- Revisor からの未検証データやエラー本文をブラウザへ素通ししない。

### 登録テストの追加・削除 (CC-PCR-RVTEST-01)

Revisor の登録テスト (審査で回す test_cases) を、CLI の `revisor repo register` で全項目を書き直さずに
Cc の管理 UI から 1 件ずつ変えられるようにする。

- `GET /v1/project-codes/:code/revisor-tests` — 登録テストの一覧 (`test_cases[]`: name / command / args /
  cwd / timeout_ms / kinds / runtime / always)。
- `POST /v1/project-codes/:code/revisor-tests` — 1 件追加。name と command は必須。args は既定 `[]`、
  cwd は既定 `.`、timeout_ms は既定 10 分 (1 秒〜60 分)。kinds は Revisor の change kind
  (`code` / `docs` / `test` / `config` / `infra` / `asset` / `generated`) か `null`。
- `DELETE /v1/project-codes/:code/revisor-tests/:name` — 名前で 1 件削除。
- 変更は毎回 Revisor の登録を読み直し (一覧キャッシュは使わない)、対象の 1 件だけを変えた test_cases を
  workflow token と Concordia actor identity 付きで送り返す。workflow は送らず、Revisor の upsert で
  workflow・notify などの既存値を保持する。成功後は一覧キャッシュを捨てる。
- command と args は Revisor と同じ文字制限 (`" & | < > ^ % !`・改行・NUL を含まない) を Cc の入口で検査し、
  cwd はリポジトリ内の相対パスに限る。
- 名前の重複・32 件超は 409、存在しない名前の削除は 404、最後の 1 件の削除は 409
  (`revisor_test_case_last`。Revisor は登録テスト 0 件の登録を受け付けない)。未登録は 409、
  Revisor 不達は 502、Revisor が更新を拒んだ場合は 502 `revisor_test_cases_update_failed` を返し、
  Revisor のエラー本文は返さない。
- 管理 UI は Rv 列の「登録テスト」から行の下に一覧を開き、追加・削除 (削除は確認付き) を行う。

## Actio との同期 (spec/faq/actio-cc-task-project-sync.md §4.2)

プロジェクトの正本は Cc の `project_codes`。Actio は `GET /v1/project-codes/admin` を 10 分ごとに取り込む。

### 改名の追跡 (CC-PCR-RENAME-01)

- `PATCH /v1/project-codes/:code` で code を付け替えると、同じ transaction で `project_code_renames` に旧 code → 新 code を残す。
- `GET /v1/project-codes/admin` の各項目は `renamed_from` (旧 code、新しい順) を返す。A→B→C なら C は `[B, A]`。いま登録されている code は旧 code として返さない (同じ code が別のプロジェクトで再登録されていれば、それを指すタスクは付け替え対象ではない)。
- Actio の同期はこれを見て、旧 code を指すタスクの `projectId` を新しい code へ付け替える (Actio 側の変更)。この履歴が残る前の改名 (`LwP` → `LP`) は、移行手順 M2 の `--rename` で補う。

### 大文字小文字の衝突 (CC-PCR-CASE-01)

- code は大文字小文字を区別するので、大文字小文字だけが違う code (`LD` / `Ld` など) の登録は止めない。
- 登録 (`POST`) と更新 (`PATCH`) の応答は `warnings` を返し、大文字小文字だけが違う既存 code があれば `{ kind: "case_collision", code, conflicts_with }` を入れる。名前を小文字にして引く経路と衝突しうることを知らせるため。既存の 3 組はそのまま残す。
