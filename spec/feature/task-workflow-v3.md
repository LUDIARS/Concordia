# Task workflow v3.0 — Actio authority

## 受入証跡の検証待ちと朝の棚卸し

Actio: `actio:d0c381f4-e18a-4227-b5bc-c480f2d4ba5a`。UX-CC-W2/W4/W5、UX-CC-S2/S3/S5、
CC-INV-02/03/04/06/07 に対応する設計案。

- **CC-TF-VERIFY-01** 委託 run が受入条件の判定を所有する。Augur の集計で観測済みの違反を
  確認できた条件だけ従来の実作業へ進める。動作記録なし・不明の条件と元の注記は
  run ID を依頼キーとして 1 件の検証待ちにまとめ、Actio で blocked とする。
  検証待ちのみの報告は完了扱いせず、実装を再投入しない。既存の完了証跡照合は維持する。
- **CC-TF-TRIAGE-01** タスク棚卸しは JST 08:00 以降の日付につき 1 回のスナップショットを保存する。
  手動実行も同じ日付の予約を使う。未着手を未達記録、人の確認待ち、重複、14 日超の放置、
  実作業に分類し、日本語の分類根拠、取得できなかったプロジェクトと件数を報告する。
  自動生成の未達記録は本文を保存したまま閉じる候補とする。確認待ちと放置は確認を促す。
- **CC-TF-TRIAGE-02** 同一スコープの同じ発行元・タイトル・本文で照合できた重複は、
  一つの保持先を示す。人間の管理者が Discord のカードで承認した
  固定済み対象だけに理由を添えて cancelled を要求し、Actio を読み戻す。
  変更済みの対象と保持先、または結果不明の更新は明示し、自動で再送しない。
  Cc は予約・提案・結果・配達状態を所有し、タスクの正本は Actio が所有する。
  中断された予約・書込みは日報の状態と Actio を照合する。同じ対象と版の結果不明の更新は
  次の棚卸しでも書き直さない。Actio の PATCH に条件付き更新はないため、更新直前の読取と
  Cc 内の直列化で変更競合の窓を抑え、書込み直後に本文と状態を照合する。
  棚卸しは本社の Actio バインディングを対象とし、auto-loop から独立する。

手動実行は `POST /v1/admin/taskflow-triage/run`。棚卸しと整理案別の結果は
`GET /v1/admin/taskflow-triage?date=YYYY-MM-DD`、管理者の承認は本社の Discord 報告チャンネルに出る質問カードから行う。

### 人の確認チェックシート（draft）

Actio `actio:ebcd8ac2-f83e-4172-bb77-a25efa8a7ef8`。UX-CC-W4 / UX-CC-S5、CC-INV-02/03/04/06。

- **CC-TF-REVIEW-01** 本社の担当者は朝の棚卸しで取得した `[確認]` の未着手タスクを日付とプロジェクト別に閲覧できる。対応 PR を示し、取得できなかったプロジェクトを明示する。Discord は件数と既存 Web への案内を配達する。整理案の承認は従来どおり。
- **CC-TF-REVIEW-02** Web の管理者が明示した確認済み・問題ありだけを、日付・対象・版・操作主体・時刻とともに Cc の台帳に予約する。問題ありにはメモを必須とする。Actio はタスクの正本、Cc は固定した一覧と操作結果の所有者。既存の Web SSO の owner/admin またはローカル管理面を利用し、更新は同一オリジンに限る。ローカル管理面では操作主体をローカル管理者と記録する。
- **CC-TF-REVIEW-03** Actio の書き込み直前に対象・版・状態を検証する。確認済みは日時・操作主体の記録とともに done、問題ありは open のままメモを追記する。両方とも独立した読取で本文と状態を照合する。変更済みは次回の棚卸しで新しい版を確認する。実行途中の停止や応答不明は結果不明として表示し、同じタスクへの更新を自動で再送しない。管理者は Actio の本文と状態を操作記録と照合する。Actio に条件付き更新がないため Cc 内の直列化と直前の読取で競合の窓を抑える。
- Web の `/taskflow/confirmations` は保存済み一覧と結果だけをページ取得する。受付は Actio の応答を待たずに返る。ここでの確認は Actio タスクの状態に適用する。リリース用確認ランとサービス操作は develop 確認フローが所有する。

> 所属ドメイン: [`agent-delegation`](../domains/agent-delegation.domain.json) · [`taskflow`](../domains/taskflow.domain.json)

Target release: 3.0.0. Source: neco, 2026-09-08; Pf fragment 01M206XEV4JRC1N3PMEZGGN2P5. The manifest version is not edited here: Revisor syncs `package.json` from the release version file just before publishing, so this line states the intended release, not the current manifest value.

This supersedes the Markdown-authority and Memoria-reconciliation rules in task-workflow.md.
UX: UX-CC-W1/W2/W5, scenarios S1/S2/S3. Invariants: CC-INV-01/02/03/04.
Domain: taskflow (task ownership and execution references); Actio owns task content and business status.

- Create and retrieve task content through Actio. Do not create task Markdown, scan it during normal operation, or fall back to Cc body storage.
- Cc retains opaque task references and execution associations. Task retrieval requires a resolved project/organization binding and an authenticated Actio identity.
- Unknown outcomes are reconciled using stable source identities. A retry must not create another task.
- Actio unavailability, missing credentials and ownership mismatches are explicit failures, never an empty task list.
- Agent instructions and continuation events contain task references. Fetch content when needed; do not automatically copy task content into PR descriptions.
- Existing task files and Memoria data are not deleted. Migration is an explicit operation with a stable source identity, not a background scan. Existing copies and historical logs require a separately authorized retention review.
- A successful PR submission is the session completion boundary. No test, restart, merge or production migration is authorized by this specification.

The incident details have not been supplied. This change reduces new copies; it does not claim that existing copies are removed or that all disclosure risks are eliminated.

## Configuration and access

`CONCORDIA_ACTIO_TASK_BINDINGS` is a JSON array. Each entry declares `repoPath` (absolute main clone path), `project` (repository name), `projectId` (Actio project reference), `ownerId` (authenticated Actio owner), `tokenEnv` (the name of an injected bearer-token environment variable), `subsidiaryId` (null for headquarters), and `teamId` (null for personal tasks). Subsidiary entries require an Actio team. Credentials must come from the existing secret injection mechanism; do not place token values in the binding or repository.

The Actio endpoint is resolved from the Excubitor catalog at request time. A catalog lookup that fails (Excubitor slow or unreachable) is reported as `actio_service_lookup_failed`, distinct from `actio_unavailable` (Excubitor reports Actio as not running); while the lookup fails, a port resolved within the last 5 minutes is reused (Actio c1ab40b2 / 7b767874 / 5cef69ae / 60ba8f11). When the lookup succeeds but reports a state other than `running` (or no valid port), the catalog state is not taken as proof that Actio stopped: the declared port and the port resolved within the last 5 minutes are probed with Actio's own `GET /api/health/live` (bounded at 3 s), and the first one answering `service: "actio"` is used. Only when none answers is the request `actio_unavailable`. Each disagreement is logged with the catalog state value and port only (2026-11-17: delegation sealing and `GET /v1/taskflow/tasks/content` failed with `actio_unavailable` while Actio itself was serving). `/api/auth/me` must report the configured owner before task I/O. Reads and writes additionally check project, owner, team and workflow source. Missing/ambiguous bindings and identity mismatches stop task operations. A Git worktree is resolved to its main clone using Git metadata only.

Example (identifiers are placeholders):

```json
[{"repoPath":"C:/workspace/Concordia","project":"Concordia","projectId":"<Actio project ID>","ownerId":"<Actio user ID>","tokenEnv":"CONCORDIA_ACTIO_TASK_TOKEN","subsidiaryId":null,"teamId":null}]
```

The service can start without task credentials, but task operations then fail explicitly. Actio may return descriptions along with list metadata. Cc processes those descriptions transiently and excludes them from the execution ledger and the in-process [overview snapshot](taskflow-failure-visibility.md#cc-tf-read-03). Taskflow HTTP responses use `Cache-Control: no-store`.

## Agent contract

### Task session provenance (CC-TF-SESSION-01)

UX-CC-W1/W2, S1/S2/S3: users must retain the issuing session and distinguish it
from the current worker when work is delegated or handed over. Actio owns the
persisted `pluginPayload.issued_by_session_id` and `working_session_id` (nullable
strings); Cc taskflow owns session validation and assignment transitions. Cc's
execution ledger remains a reference/association index, not a second authority.

- A session-created task records its issuing session at creation. Delegation
  records the parent as issuer, and remaining work records the reporting child.
  The issuer is immutable across assignment changes and idempotent create retries.
- Human/system-created and imported/historical tasks can have null or absent
  session fields. Never infer an issuer from legacy `source_session`, a reader,
  or the session importing historical work.
- A newly created task has no worker. Delegated children become workers after
  registration. Explicit task state updates assign/hand over a worker, and
  release or session end clears only that session's assignment. A stale release
  must not erase a successor. Session IDs must match the task repository and
  organization. The old `source_session` update spelling remains a worker alias;
  creation no longer writes the issuer there.
- List/content/overview expose both fields, normalizing missing fields to null.
  Reading a task never claims it. Preserve unrelated plugin metadata on updates.
- Cc serializes metadata changes per task; expected-worker checks reject stale
  updates. Actio is updated before the local association mirror. Unknown remote
  outcomes must be reconciled by reading the same task, not making another task.
  This contract assumes the Cc-owned plugin metadata has one Cc writer; it does
  not introduce cross-server distributed assignment or change Actio authorization.
- Acceptance: distinct parent/child IDs, immutable issuer on retry/handoff,
  old/import null compatibility, explicit claim/release and stale-release denial,
  preserved metadata, scope rejection, and surfaced remote failures. Rollback
  leaves these optional fields in Actio; no historical backfill or live migration.
- 回帰検査（Actio `actio:b83d93f2-145b-41f1-9b10-38a2bc3df0d3`）では、同じ未割当状態を前提とする二つの担当変更のうち一方だけが成功し、成功した担当が Actio と Cc の台帳に一致して残ることを確認する。PATCH が失敗した場合は、同じタスクで再試行が成功するまで台帳を更新しない。

Approved by neco on 2026-09-26: 「実装とテストを進める」 after design confirmation.
Implementation and regression tests are authorized; service restart is not.

### Explicit local deployment

UX-CC-W1/W2/W5 and CC-INV-01/02/03/04 apply: Actio owns task content/status;
Cc owns execution references and validates repository, project and organization.
The local adapter must preserve those boundaries even when no bearer credential is used.

Bindings may explicitly select `authMode: "loopback"`, with `ownerId: "actio-local"`,
no `tokenEnv`, and null subsidiary. A registered team requires the additional checks in CC-AT-TEAM-01. This is only for headquarters tasks
on the existing Actio local deployment. The adapter uses the catalog port at
`127.0.0.1`, rejects redirects, and requires `/api/auth/me` to report the configured
owner, `localMode: true`, and `access: "loopback"` before each task operation.
Missing bearer credentials never select local authentication automatically.
Bearer bindings must reject local-mode responses, which do not establish that the
bearer credential was verified. Subsidiary rollout remains separately scoped; local teams follow CC-AT-TEAM-01.
This authentication contract is `CC-AT-LOCAL-01`.

The existing `CONCORDIA_ACTIO_TASK_BINDINGS` environment setting takes precedence.
When absent, bindings can be supplied as `actioTaskBindings` in Excubitor's encrypted
per-service runtime configuration (`EXCUBITOR_SERVICE_CONFIG_JSON`). The value is
validated using the same binding schema; malformed explicit configuration fails
explicitly. An absent binding list or an empty array enables local registration discovery.
No tokens, task bodies or machine-specific paths are committed here.
Changing encrypted runtime configuration requires an authorized Cc restart.
Configuration precedence and fail-closed validation are `CC-AT-CONFIG-01`.
The catalog endpoint takes precedence over historical process observations;
an explicitly invalid catalog port fails rather than selecting an old endpoint
(`CC-AT-PORT-01`).

For headquarters personal work, `CC-AT-DISCOVERY-01` resolves the existing repository
project code against Actio's current `/api/projects/cc` registration. No additional
per-repository Actio binding is required. Exact code, Git main-clone identity, and
verified local authentication are mandatory; team registrations are not converted
to personal tasks. Explicit bindings retain precedence. A bearer-only deployment
does not enable local discovery, and invalid credentials never select loopback.
See [Cc worktree creation](implementation-worktree.md) for the creation tool,
ignored reference metadata, ownership, and same-branch recovery contract.

Acceptance covers explicit-mode validation, identity/transport mismatch denial,
catalog-port precedence over stale observations, unchanged bearer requests, and
post-deployment task create/read/status/idempotency verification. Existing tasks
are not migrated automatically. Rollback removes the new configuration and stops
dispatch; it does not re-enable Markdown writes.

- `POST /v1/taskflow/tasks`: `{session_id, request_id: UUID, title, body, kind?, memory_links?, due_at?}`. Returns `reference: actio:<id>` and `repo_path`. Reuse the same request ID for retries; changed content with the same identity is rejected.
- `GET /v1/taskflow/tasks/content?session_id=...&reference=actio:...`: resolves the requesting session's repository and organization before reading the task. The existing Cc API access boundary remains in force; a session ID is a routing identifier, not a new authentication credential.
- `PATCH /v1/taskflow/tasks/state`: use the returned `repo_path` and `task_path=actio:<id>`. Actio owns business status; Cc stores execution associations. Organization reassignment through this endpoint is rejected.
- Normal task lookup and residual generation never instantiate the legacy Markdown store or Memoria reconciler.
- Implementation delegation moves the rendered request to Actio before persisting its run, queue payload or prompt file. Those artifacts contain references and operational metadata. Existing implementation queues without an Actio reference stop for explicit migration.
- The morning scheduler reads Actio deadlines, groups references by project/organization, and dispatches within that repository. Confirm intake creates Actio confirmation tasks using a stable PR identity.
- PR descriptions are authored from the change and verification scope. The automatic task-Markdown-to-PR loader is disconnected.

## Explicit migration

`POST /v1/taskflow/tasks/import` accepts `{session_id, source: "memoria" | "markdown", source_id, title, body, status, kind?, memory_links?, due_at?}`. Select source records within the authorized project before calling it. Use the Memoria record ID (with instance qualifier if needed) or the stable repository-relative legacy task path as `source_id`. For Markdown, read status and execution information from Cc's old ledger rather than trusting stale frontmatter. Map Memoria todo/doing/done to pending/delegated/done; preserve cancelled. The current session determines the destination project and organization.

The importer holds the submitted body only for the Actio operation and returns the new reference. A lost response can be retried with the same source identity; it does not create a second Actio task. Keep the response-to-source mapping in the authorized migration record, and read the destination back before changing operational references. Update the current task to the new reference; task files are never silently followed as a fallback. No batch migration or deletion runs on boot.

Old files, historical Cc records, old prompt files, transcript caches, Memoria records, the separate personal fallback-task API, and legacy non-taskflow integrations are not purged by this release. User-authored manuals may still contain old file instructions; review them before rollout. Backend migration 110 upgrades shipped built-in instructions and adds the Actio confirmation reference; it preserves unrelated custom instructions.

### Runtime instructions (CC-TF-ACTIO-INSTR-01, 2026-10-14)

Source: Pf fragment 01M206XEV4JRC1N3PMEZGGN2P5 recheck (2026-10-14) — the run 6ce15f62 still received "作業 → task md (spec/tasks/) に分解" as its work manual, because migration 110 matched only one shipped wording. Actio task: actio:1df0070f-bf2f-449f-99c5-e3f848271b49.

- Plan approval (`taskflow/task-instructions.ts` `planApprovedInstruction`, sent from `bootstrap/core.ts` `onPlanApproved`) asks the session to register each decomposed task in Actio and work from the returned `actio:<id>`. It does not ask for task Markdown or the reconciler.
- Backend migration 136 (`db/taskflow-actio-instructions.ts`) replaces every shipped task-file phrasing left in inject manuals and the built-in branch rule by substring, so user-added sentences around them survive. A manual equal to the shipped text without the state sentence becomes the current default. A built-in rule still titled "実装前の task md 分解を必須化" is renamed to the Actio rule, or disabled (not deleted) when the Actio rule already exists.
- The bundled `cc-work-management` skill tells agents to register and read tasks through Actio.
- Existing files under `spec/tasks/` are not deleted. Code comments that cite them (`@implements spec/tasks/...`) are references, not runtime instructions, and stay.
- Not decided here (left to the fragment owner): access control and retrieval scope for Actio task content, and the migration/retention/deletion conditions for existing task files and Memoria data.

## Validation and rollout

### Failure diagnostics and local PR evidence (CC-TF-DIAG-01)

Actio `actio:22ceb36c-4411-441e-99c8-fe0520d3e320` の伏せ字は JSON の資格情報にも適用し、伏せ字済みの結果は再処理しても変わらない。

Taskflow owns completion orchestration and safe failure classification; Actio owns
task content/status and Revisor owns local PR state. UX-CC-W2/W3/W5 and
CC-INV-03/04/08 require that unavailable evidence never becomes a missing PR or
successful completion. Interactive completion must pass the Revisor reader to
goal evaluation. A failed Revisor lookup stops evaluation with a dedicated code.

HTTP and runtime boundaries classify known failures into fixed reason codes.
Unknown exceptions are internal failures, not Actio outages. Logs and notifications
must not include raw exception messages, request queries, bodies or credentials.
For unclassified exceptions (`taskflow_internal_error`) the HTTP boundary
(`src/api/taskflow.ts` onError) additionally logs a diagnostic built by
`src/taskflow/failure-diagnostics.ts`: the exception name, the message after
secret redaction, URL-query and absolute-path stripping (single line, at most
200 characters), the first application stack frame as a repository-relative
`path:line:col`, and the cause's name and identifier-shaped code (for example
`UND_ERR_CONNECT_TIMEOUT`). These fields are log-only; the API response keeps the
fixed `reason` code and its shape does not change (Actio task e705cc7d, #27).
Existing human-response confirmation deduplication remains in force. API clients
receive a safe reason code and a status distinguishing conflicts, upstream failures,
unavailability and internal errors. Retries retain the original task identity.
Regression checks cover local PR propagation, failed lookup without a PR-missing
notification, safe diagnostics, and preserving existing confirmation waits.

Production TypeScript compilation is checked without emitting files. Unit coverage accompanies the Actio route: binding validation and repository-key normalization, worktree-to-main-clone identity, transport owner verification and unknown-outcome reporting, ownership scoping and source-identity deduplication in the task client, store binding resolution and one-delegation-per-task claiming, the create/import/content API contract, delegation body sealing, morning grouping, decomposition exactly-once, migration 110's instruction upgrade, migration 136's broadened replacement and the plan-approval instruction. These are offline tests against injected doubles; they do not exercise a live Actio instance. Required later checks against a real service: authenticated owner/team isolation, missing credentials, timeout-after-commit retry, duplicate input conflict, queued-run migration, residual idempotency, task status updates, confirmation completion and an agent fetching its task without a body-bearing prompt file. No startup or runtime test is authorized in this session.

Rollout requires Actio registration (or explicit scoped bindings/credentials), explicit source migration as appropriate, and a separately authorized Excubitor restart from the main clone. Rollback must not silently restore task-file writes: stop task dispatch first and retain Actio references. This PR does not update live configuration, migrate production records, restart services or merge.

Actio-side rollout gate (source inspection, not a runtime finding): the current `modules/task/routes.ts` single-task GET checks team access but does not check ownership for personal tasks; `src/middleware/auth.ts` continues invalid authentication as anonymous. Cc's response validation cannot protect direct Actio access. Before importing sensitive tasks, enforce authenticated access and personal/team authorization on Actio's task surfaces, and verify denial with separately authorized tests. This Cc PR does not implement those Actio changes. A task-only service credential scoped to the intended project/team and a metadata-only listing API are recommended follow-ups; the existing source/sourceRef uniqueness already supplies creation deduplication.

## Project-scoped discovery (CC-AT-SCOPE-01)

UX-CC-W1/W2/W5, scenarios S1/S3, CC-INV-01/02/03/04: a user must be able to
retrieve an existing project's tasks without an unrelated project's ambiguous
team registration blocking that lookup. Actio owns content, status, identity and
team membership; Cc owns binding selection and execution references.

Project-scoped list/overview and single-repository operations select candidate
bindings before registration ambiguity checks and task I/O. Project names remain
case-insensitive; repository selectors retain canonical main-clone resolution.
Explicit headquarters bindings suppress discovery for their repository even if
their project label differs. Bearer-only deployments never enable local discovery
when selection yields no configured binding. Organizational checks remain intact.

A selected multi-team project resolves to a team-less binding with its registered
team candidates (CC-AT-TEAM-02); it no longer fails closed. Unscoped queries still validate
all candidates and never silently omit an ambiguous project. Team ambiguity is a
safe HTTP 503 configuration failure, not an opaque HTTP 500. No task, permission,
team assignment or credential is rewritten as part of selection.

Acceptance: valid single-team lookup despite unrelated ambiguity; no unrelated
task reads; selected/unscoped ambiguity rejection; explicit/bearer/subsidiary
isolation; canonical repository identity; unchanged status/organization filters
on list and overview. Rollback reverts selection changes without data migration.
Local test execution, service restart and merge require separate authorization.

## Local team task access (CC-AT-TEAM-01)

UX-CC-W1/W5, CC-INV-02: local discovery preserves exactly one registered teamId instead of converting team work to personal work. Multiple registered teams are handled by CC-AT-TEAM-02; explicit bindings retain precedence. Local subsidiary bindings and bearer-to-local fallback remain forbidden. Every team operation verifies loopback identity and the matching leader entry from Actio /api/teams before task I/O. Actio owns authorization and task state; its task routes must independently enforce the verified local-owner team policy. No team membership, owner privilege, or project assignment is rewritten.

Recovery: deploy the Actio route authorization fix before using team bindings. On authorization or discovery failure, preserve the original task source identity and report failure; do not redirect to personal scope. Acceptance covers single-team preservation, multi-team rejection, missing/wrong/member team denial, and existing identity/subsidiary/bearer rejection cases.

For local team creation Cc sends the verified single local owner as assigneeId, satisfying Actio's required assignee without inventing a different recipient. Personal and bearer bindings keep their existing payload.

## Multi-team projects and explicit delegation team (CC-AT-TEAM-02)

Actio task: `actio:64ae686f-78e7-4c07-9ad1-037cc3e99aa1` (2026-10-01). A project registered to
several Actio teams is a legitimate state (e.g. Cernere in LUDIARS-Foundation and GLab). Tasks
can be filed from either team; a team's backlog only shows tasks on that team.

- Discovery (`src/taskflow/actio-project-binding.ts`): 0 / 1 registered teams keep the previous
  binding. 2+ teams produce one team-less binding (`teamId: null`) that carries
  `teamCandidates` (the registered teamIds). Cc never picks one of them by itself.
- Selection (`src/taskflow/actio-team-selection.ts`, pure): `selectActioTeam(binding, requested)`
  returns the binding unchanged when nothing is requested, uses the requested team only when it
  equals the binding's team or is one of its candidates, and otherwise throws
  `ActioTeamSelectionError` (code `actio_team_invalid`, with the candidate list). A configured
  binding's team is never overridden.
- Scope (`src/taskflow/actio-task-client.ts`): a team-less multi-team binding accepts tasks whose
  team is `null` or one of its candidates, so a team task created by explicit selection can still
  be read, claimed and updated through the repository binding.
- Delegation (`src/delegation/contracts.ts`, `src/delegation/actio-task.ts`, `src/api/delegation.ts`,
  `src/mcp/delegation-server.ts`): `POST /v1/delegation/invoke` and MCP `delegation_invoke` accept an
  optional `actio_team_id`; it is passed to `TaskStore.create` as `teamId`. Without it a multi-team
  project gets a team-less task (Actio accepts `teamId: null`: minimal input mode, no lane or
  assignee requirement, no team/project membership check).
- Failure (`src/delegation/seal-failure.ts`, `src/delegation/service.ts`): when sealing fails, the
  invoke error keeps the historical text and adds `detail: { code, message }` from
  `src/taskflow/failure.ts`. When the binding is multi-team, `detail.candidate_team_ids` and a hint
  to pass `actio_team_id` are added. Raw exception text, tokens and configuration values are never
  returned.

Recovery: pass `actio_team_id` with one of `candidate_team_ids`, or omit it for a team-less task.
Rollback reverts these files; no data migration is involved.

## Paged Actio task lists (CC-AT-PAGE-01, CC-AT-PAGE-02)

Actio task: `actio:132eb405-9ca2-4e25-86c5-a65b6c782af5` (2026-10-17). Actio's `GET /api/tasks`
moves to summaries (no `description` / `requirements` / `completionEvidence` / `publicSummary`;
`pluginPayload` stays) with keyset pages: `{ tasks, nextCursor }`, `limit` default 100 and maximum
500, opaque `cursor`. Older Actio returns `{ tasks }` with full rows and no `nextCursor`. Cc is
changed first and works against both, so it can ship before the Actio change.

- Pager (`src/taskflow/actio-task-pages.ts`): every list request keeps the caller's filters and
  sends `limit=500`; `cursor` is sent only for a continuation page (CC-AT-PAGE-01,
  `actioTaskPagePath`). A missing, `null` or empty `nextCursor` marks the last page, which is how
  an older Actio response ends after one page (CC-AT-PAGE-02, `nextActioTaskCursor`). A repeated
  cursor, a response without a `tasks` array, or more than 1000 pages is refused instead of looping.
- Workflow client (`src/taskflow/actio-task-client.ts`): `list()` reads every page; `description`
  is optional on listed rows. Work that needs the body reads `GET /api/tasks/:id`: the duplicate
  check in `create()` reads the full task before comparing content when the listed row has no
  description. Listed documents (`scan` / `findForProject`) may carry an empty body; readers that
  show or edit a body go through `read()` / `get()`.
- Fallback sync (`src/fallback-tasks/actio-client.ts`): `findByConcordiaId` pages through
  `scope=all&pluginId=concordia` and stops at the first page holding the `pluginRef`. Actio has no
  `pluginRef` filter, so the page walk is the narrowing. A malformed list is reported as
  `unavailable` (retried later), never as "not found".
- Migration input (`src/developer-tools/actio-sync-migration/sources.ts`): reads every page with
  `include=description`, because the plan compares bodies.
- Other `GET /api/tasks` callers in Cc read Memoria (`src/memoria/client.ts`,
  `src/morning/scheduler.ts`, `src/discord/commands/mmtask.ts`, the Memoria pull procedure in
  `src/delegation/parttimer-prompts.ts`); they are a different API and are unchanged. Actio reads by
  id (`src/bounty/actio-adapter.ts`, `getReference`, dependency reads in `planning()`) are unchanged.

Rollout: merge and deploy this Cc change, then the Actio contract. Rollback reverts these files;
no data migration is involved.

## CC-TASK-MERGE-END-01: マージまで委託を継続する

価値 UX-CC-PRODUCT。利用者が失うと困る状態は、PR提出後に委託セッションが終了し競合修正・再審査・マージが取り残されること。
状態所有者: PR状態はRevisor、終了ladderはCc taskflow。不変条件: open/missingのPRでは自動終了しない。mergedかつ残作業noneかつ未回答質問なしの場合だけ、対象runの子セッションの終了を予約する。親や対話セッションを終了しない。
既存のマージ許可を再質問せず、審査ゲートと人間判断要求は維持する。検証はsession-end.test.tsとruntime.test.ts（mergedで子を終了、openでは継続）、復旧は終了判定の変更をrevertする。永続状態の移行なし。

## CC-TF-EXEC-01: 実行状況 (サイドカー) の可視化

価値 UX-CC-W2 (委任後も仕事を見失わず、重複依頼せずに再開できる)、補助で UX-CC-W3。
利用者が失うと困る状態は、委託した仕事が「受け取られたか」「いま何をしているか」「なぜ止まったか」が
Taskflow 画面から分からず、セッション一覧や Discord を辿らないと再開・再依頼の判断ができないこと。

Taskflow の各行に、タスクの業務状態 (`status`、正本は Actio / task state) とは別の **実行状況** (`execution`) を出す。
両者を一つの値に混ぜない。実行状況は委託 run・子セッション・PR・transcript から毎回導出する読み取りモデルで、保存しない。

| 項目 | 意味 | 導出元 |
|---|---|---|
| `state` | `not_started` / `queued` / `launching` / `received` / `working` / `waiting` / `stopped` / `finished` | run の status、子セッションの status |
| `assignee` | 担当 (既存の `assignee` と同じ) | runtime → session metadata → run |
| `received_at` | 受領した時刻 (子セッションが起動した時刻) | 子セッションの `started_at` |
| `current_action` | いま何をしているか。最後の tool 名、または作業中のタスク名 | transcript の最新 `tool-use` の `name` / session `current_task` |
| `last_response` | 最後の応答 (先頭 280 文字) と時刻 | transcript の最新 assistant `text` |
| `stop_reason` | 止まった理由。止まっていなければ null | run の `error`、`blocked` / `failed` / `spawn_failed`、子セッションの終了 |
| `artifacts` | 成果物リンク: PR、作業ブランチ | PR 記録、run の `spawn_branch` |

- 状態所有者: run 状態は delegation、セッション状態は sessions、PR は pr_records (Revisor 由来)。この読み取りモデルはどれも書き換えない。
- 不変条件:
  - CC-TF-EXEC-INV-01: 実行状況はタスクの業務状態を上書き・推定しない (`status` と `execution.state` は独立)。
  - CC-TF-EXEC-INV-02: tool の入力 (`input_preview`) は出さない。出すのは tool 名だけ。応答本文は 280 文字で切る。
  - CC-TF-EXEC-INV-03: transcript の読み出しは表示対象行の子セッション (最大 100 件) に限り、各セッションの末尾 50 行だけを (session_id, ts) index で引く。末尾 50 行に無い項目は null (CC-NODE-01)。
  - CC-TF-EXEC-INV-04: 導出できない項目は null とし、推測で埋めない。
- 復旧: 読み取り専用で永続状態の移行は無い。不具合時は該当 PR を revert する。
- 検証: `src/taskflow/execution-view.test.ts` (状態導出・停止理由・応答切り詰め・tool 入力非表示)、`src/db/transcript-logs-repo.test.ts` (最新行の一括取得)。

## Actio とのタスク同期 (CC-TF-SYNC)

設計の正本: [Actio と Concordia のタスク・プロジェクト同期](../faq/actio-cc-task-project-sync.md) の推奨案 A。neco 指示 2026-10-11「Actio と Concordia は同一のタスクを持つべき」。

- 正本の分担: タスクの本文と状態は Actio、プロジェクト登録は Cc (`project_codes`)。Cc は `actio:<id>` を参照するだけで、委託の実行回 (run) のために task を作らない。
- 状態所有者: task の本文・状態・`pluginPayload.runs[]` は Actio。run の状態は delegation_runs。`taskflow_task_state.status` は Actio を読んだ結果のキャッシュ。

### CC-TF-SYNC-01: 作業単位のキー (work key)

委託から task を決めるキーは描画後の本文ではなく、次の順で決める (`src/delegation/work-key.ts`)。

1. `args.taskflow_reference` (`actio:<id>`) があれば、その task を再利用する。
2. タスク仕様 (`spec/tasks/<file>.md`) が依頼の 1 行目 (`task` 引数) か `task` 以外の引数にあれば、`work:<repoKey>:<path>` (1 行目を優先)。設計ファイル (それ以外の `spec/` の md) は、依頼の 1 行目にあるときだけ作業の指定とみなす。本文の 2 行目以降に挙がった spec はタスク md も設計ファイルも参考資料として扱い、キーにしない。共通の前置きで前段のタスク md を挙げた別々の委託を 1 つの task に束ねない (束ねると 2 本目が `task_execution_conflict` になる) ため。
3. どちらも無ければ `work:<repoKey>:<branch>:<題名の正規化>`。

作業単位のキーで一致した既存 task は、本文が違っても同じ作業として再利用する (`reuseExisting`)。本文に依存する従来のキー (`session:` / `remaining:` など) は、これまでどおり内容の食い違いを拒否する。

### CC-TF-SYNC-02: 引き継ぎの再利用と taskflow_reference 入力

- 同じ (リポジトリ, ブランチ) に、task に結びついた run が残っていて、その run が終わっている (session が lost / ended、または run が completed / failed / spawn_failed) なら、その task を再利用する。作業中の run が残っている task は選ばない。完了・取り消し済みの task は引き継がず、作業単位のキーで決め直す (`src/delegation/handoff-task.ts`、`src/db/delegation-task-runs.ts`)。
- `POST /v1/delegation/invoke` と MCP `delegation_invoke` は `taskflow_reference` を明示入力として受ける。`args.taskflow_reference` と食い違えば `taskflow_reference_conflict` (400) で拒否する。引き継ぎ専用のテンプレートは、入力スキーマで `taskflow_reference` を required にして渡すことを必須にする (現時点で専用テンプレートは無い。一般テンプレートの引き継ぎは自動判定で拾う)。
- 既存 task を続けるときの新しい指示は、本文の末尾へ「続きの指示 (run <id>)」として追記する。子は追記込みの本文を Actio から読む。同じ指示が本文に含まれていれば追記しない。

### CC-TF-SYNC-03: run と task は多対 1

- `pluginPayload.runs[]` に `{ run_id, session_id, started_at, ended_at, end_reason }` を追記する (`src/taskflow/task-runs.ts`)。run の開始時に、終わっていない前の記録は `superseded` で閉じる。run が completed / failed になったら、その run の記録を閉じる。記録の書き込みに失敗しても run の終了処理は止めない。
- 「1 つの task は同時に 1 run」の排他は保つ。前の run が終わっていれば (CC-TF-SYNC-02 と同じ判定)、新しい run を受け入れる。書き込みは読んだ前の run を条件にするので、2 つの run が同時に引き継ぐことはない。run の行がまだ無い (封印直後) run は作業中として扱う。
- run の記録を書けなかった封印は、取った排他を返してから失敗する。
- 新しい run が始まるとき、未着手・終了済みの task は作業中 (`in_progress`) に戻す。依存待ち (`blocked`) は人の判断を残すため変えない。

### CC-TF-SYNC-04: タイトル

task のタイトルはテンプレートの題名ではなく、依頼の要約 (`task` 引数の 1 文目、無ければ本文の 1 行目) を 80 文字までで使う (`src/delegation/task-title.ts`)。テンプレート名は `pluginPayload.template` に残す。

### CC-TF-SYNC-05: 状態の写しの照合

`taskflow_task_state.status` は Actio のキャッシュと位置づける。10 分ごとの照合ジョブ (`src/taskflow/state-reconcile*.ts`) が `ActioTaskStore.scan` を読むだけで (Actio へは書かない)、食い違った Cc の列を Actio に合わせる。Actio が止まっている間は次の周期を待つ。

### CC-TF-SYNC-06: 移行手順 M1〜M6 (dry-run 既定)

`node --import tsx tools/actio-sync-migration.mjs --actio-url <url> --cc-url <url> [--db <concordia.db>] [--rename OLD=NEW] [--out <file>]` は、Actio と Cc を読むだけで計画を JSON に書き出す。接続先のポートは各サービスの `excubitor.catalog.yaml` を正本とし、コードに埋め込まない。

| 手順 | 計画 | 適用 |
|---|---|---|
| M1 | 同じプロジェクト・同じ branch の未完了 v3 task を組にし、新しい方を残して古い方を `cancelled` + `pluginPayload.superseded_by` にする案。branch が分からず題名だけが同じ組は `review_required` | `review_required` でない組だけ |
| M2 | Cc の `renamed_from` と `--rename` で、消えた code を指すタスクを新しい code へ | 計画時の code のままのものだけ |
| M3 | チームが 1 つのプロジェクトは team-less タスクをそのチームへ。複数チームは候補だけ並べる | 1 チームの分だけ |
| M4 | Memoria 由来で `projectId` が空の未完了タスクを、`category` の語と code / プロジェクト名の完全一致で 1 つに決まるものだけ候補にする | 決まったものだけ |
| M5 | 旧 md タスクのうち直近 (下記) の pending / delegated を `work:<repoKey>:<path>` で作る案。作り先と題名を添える。ほかは archive 候補。作り先が決まらないものは `unbound` | 作成 + 参照の置換、archive |
| M6 | Cc の status と Actio の status の食い違い | 照合ジョブが直す |

実装: 計画は `src/taskflow/sync-migration-types.ts`、`src/taskflow/sync-migration-duplicates.ts` (M1)、`src/taskflow/sync-migration-renamed-codes.ts` (M2)、`src/taskflow/sync-migration-teams.ts` (M3)、`src/taskflow/sync-migration-memoria.ts` (M4)、`src/taskflow/sync-migration-legacy.ts` (M5)、`src/taskflow/sync-migration-legacy-recency.ts` (M5 の直近)、`src/taskflow/sync-migration-legacy-describe.ts` (M5 の作り先と題名)、`src/taskflow/sync-migration-status.ts` (M6)、`src/taskflow/sync-migration-plan.ts`、適用は `src/taskflow/sync-migration-apply.ts` と `src/taskflow/sync-migration-legacy-apply.ts` (M5)。M5 の I/O は `src/developer-tools/actio-sync-migration/legacy-activity.ts` (git)、`legacy-documents.ts` (md)、`legacy-actio.ts` (Actio)、`legacy-state.ts` (Cc の状態行)、`legacy-ports.ts`、`legacy-io.ts`。CLI は `tools/actio-sync-migration.mjs` が入口で、引数は `src/developer-tools/actio-sync-migration/args.ts`、読み取り (Actio と Cc の GET、Cc DB の readonly) は `src/developer-tools/actio-sync-migration/sources.ts`、実行は `src/developer-tools/actio-sync-migration/run.ts`。

適用は人が計画を確認した後だけ、`--apply M1,M2,M3,M4,M5 --plan <dry-run の出力>` で行う。M1〜M4 の更新は Actio API (`PATCH /api/tasks/:id`) だけで、DB へ直接書かない。更新の直前に task を読み直し、計画の前提が崩れたもの (完了済み・移動済み・チーム設定済み) は飛ばして結果ファイルに残す。

M5 (旧 md タスク、neco 判断 2026-10-12):

- 直近: 状態行の `updated_at` (0 なら md ファイルの git 最終コミット時刻) が実行日から `--legacy-recent-days` 日 (既定 30) 以内。時刻が分からないものは直近に数えない。
- 作り先: 委託と同じ Actio binding の規則 (明示の binding、無ければ repo のプロジェクトコードと Actio の登録 `GET /api/projects/cc` の完全一致。チームは 1 つならそれ、複数なら team-less)。その repo の本社 binding が 1 つに決まらないもの・子会社の行・md が読めないものは `unbound` に回し、作らず archive もしない。
- 題名: CC-TF-SYNC-04 と同じ規則で md の見出し (無ければ frontmatter の `task`、本文の 1 行目) から作る。本文・`kind`・`memory_links` は md を引き継ぐ。
- 作成: `ActioWorkflowClient.create` (`reuseExisting`) で作る。同じ作業単位のキーの task が既にあればそれを使う。接続は `ActioTransport` (毎回 `/api/auth/me` で身元を確かめる) で、`--actio-url` は loopback のみ。
- 参照の置換: 作った行は `taskflow_task_state.task_path` を `actio:<id>` に、`actio_task_id` を同じ id に置き換える (実行時の `registerActioReference` と同じ組)。置き換え先の行が既にあれば置き換えない。
- archive: Cc の taskflow に archive の仕組みは無かったので、`task_path` を `archived:<元の path>` に置き換える。旧 md の行としても Actio 参照としても読まれなくなり、接頭辞を外せば戻せる。
- Cc の DB に直接書くのはこの `task_path` の置換 (と組になる `actio_task_id`) だけ。Actio へは API だけ。適用の直前に行と binding を読み直し、状態が変わった行・作り先が変わった行は飛ばして結果ファイルに残す。

- 復旧: 照合ジョブと引き継ぎ判定は該当 PR の revert で止まる。run の記録 (`runs[]`) と本文への追記は Actio に残るが、読む側は未知の項目を無視する。移行の適用結果は結果ファイルに task ごとに残るので、その一覧から Actio で戻す。
- 検証: `src/delegation/work-key.test.ts`、`task-title.test.ts`、`handoff-task.test.ts`、`actio-task.test.ts`、`task-run-end.test.ts`、`src/db/delegation-task-runs.test.ts`、`src/taskflow/task-runs.test.ts`、`state-store-actio.test.ts`、`actio-task-client-runs.test.ts`、`state-reconcile.test.ts`、`sync-migration.test.ts`、`sync-migration-legacy.test.ts`、`src/developer-tools/actio-sync-migration/args.test.ts`、`run.test.ts`、`legacy-io.test.ts`。
